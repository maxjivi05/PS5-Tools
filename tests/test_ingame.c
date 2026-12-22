#include "../src/ingame/ig_core.h"
#include "../src/ingame/ig_gpu.h"
#include "../src/ingame/ig_inject.h"
#include "../src/ingame/ig_pad.h"
#include "../src/ingame/ig_ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

static int fails;
static int checks;

#define CHECK(cond)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(cond)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); \
            fails++;                                                   \
        }                                                              \
    } while (0)

#define FORMAT_BGRA8 0x8000000000000000ull
#define FORMAT_RGBA8 0x8000000022000000ull
#define FORMAT_PQ 0x8100070422000000ull

static uint64_t g_clock = 1000000;

uint64_t ig_now_us(uint64_t tsc_hz)
{
    return tsc_hz ? g_clock : 0;
}

static void test_shader(void)
{
    static const uint32_t want[] = {
        0x8f108310, 0x8f118311, 0x4a000010, 0x4a020211, 0xd5690002, 0x00001d01, 0x4a040102, 0xe00c2000, 0x80020402, 0x4a00000c, 0x4a02020d, 0xbf8c3f70, 0x7c1a0e80,
        0x877e6a7e, 0xf0001f08, 0x00000800, 0x080e0ef2, 0xbf8c3f70, 0xd54b0008, 0x04120f08, 0xd54b0009, 0x04160f09, 0xd54b000a, 0x041a0f0a, 0xf0203f08, 0x00000800,
        0xbf810000,
    };
    uint32_t code[IG_CODE_WORDS];
    ig_shader(code);
    CHECK(memcmp(code, want, sizeof(want)) == 0);
    for (size_t i = sizeof(want) / 4; i < IG_CODE_WORDS; i++)
        CHECK(code[i] == 0xbf9f0000u);
}

static void test_tiles(void)
{
    static uint8_t seen[0x10000 / 4];
    int unique = 1;
    for (uint32_t y = 0; y < 128; y++)
        for (uint32_t x = 0; x < 128; x++) {
            uint64_t at = ig_tiled_offset(1920, x, y);
            unique &= at < 0x10000 && at % 4 == 0 && !seen[at / 4];
            seen[at / 4] = 1;
        }
    CHECK(unique);
    CHECK(ig_tiled_offset(1920, 128, 0) == 0x10000);
    CHECK(ig_tiled_offset(1920, 0, 128) == 15 * 0x10000);
    CHECK(ig_tiled_bytes(1920, 1080) == 15 * 9 * 0x10000);
    CHECK(ig_tiled_bytes(3840, 2160) == 30 * 17 * 0x10000);
}

static void test_surface(void)
{
    ig_video_buffer b[3] = {{.data = 0x10000000}, {.data = 0x20000000}, {.data = 0x30000000}};
    const ig_video_attribute good = {.width = 3840, .height = 2160, .format = FORMAT_PQ};
    ig_video_attribute a = good;
    ig_surface s;
    CHECK(ig_surface_read(&s, b, 3, &a) == IG_WHY_NONE && s.count == 3 && s.color == IG_COLOR_PQ && s.address[2] == 0x30000000);
    a.format = FORMAT_RGBA8;
    CHECK(ig_surface_read(&s, b, 3, &a) == IG_WHY_NONE && s.color == IG_COLOR_RGBA);
    a.format = 0x8100070421000000ull;
    CHECK(ig_surface_read(&s, b, 3, &a) == IG_WHY_FORMAT);
    a = good;
    a.dcc_control = 1;
    CHECK(ig_surface_read(&s, b, 3, &a) == IG_WHY_COMPRESSED);
    a = good;
    a.tiling = 1;
    CHECK(ig_surface_read(&s, b, 3, &a) == IG_WHY_LAYOUT);
    a = good;
    a.width = 3836;
    CHECK(ig_surface_read(&s, b, 3, &a) == IG_WHY_SIZE);
    a = good;
    a.height = 4320;
    CHECK(ig_surface_read(&s, b, 3, &a) == IG_WHY_SIZE);
    a = good;
    a.pitch = 4096;
    CHECK(ig_surface_read(&s, b, 3, &a) == IG_WHY_LAYOUT);
    a = good;
    b[1].meta = 0x40000000;
    CHECK(ig_surface_read(&s, b, 3, &a) == IG_WHY_COMPRESSED);
    b[1].meta = 0;
    b[1].data = 0x10010000;
    CHECK(ig_surface_read(&s, b, 3, &a) == IG_WHY_LAYOUT);
    b[1].data = 0x20000100;
    CHECK(ig_surface_read(&s, b, 3, &a) == IG_WHY_LAYOUT);
    CHECK(ig_surface_read(&s, b, 0, &a) == IG_WHY_LAYOUT);
    CHECK(ig_surface_read(&s, NULL, 3, &a) == IG_WHY_LAYOUT);
}

static void test_colors(void)
{
    uint32_t px[4] = {0xff112233u, 0x80402010u, 0, 0xffffffffu};
    ig_convert(px, 4, IG_COLOR_RGBA);
    CHECK(px[0] == 0xff112233u);
    ig_convert(px, 4, IG_COLOR_BGRA);
    CHECK(px[0] == 0xff332211u && px[1] == 0x80102040u);
    uint32_t hdr[4] = {0xffffffffu, 0xff000000u, 0, 0x80808080u};
    ig_convert(hdr, 4, IG_COLOR_PQ);
    CHECK(hdr[0] >> 24 == 255 && (hdr[0] & 255) >= 146 && (hdr[0] & 255) <= 150);
    CHECK((hdr[0] & 255) == (hdr[0] >> 8 & 255) && (hdr[0] & 255) == (hdr[0] >> 16 & 255));
    CHECK(hdr[1] == 0xff000000u && hdr[2] == 0);
    CHECK((hdr[3] & 255) >= 73 && (hdr[3] & 255) <= 75);
}

static void test_stats(void)
{
    static ig_stats s;
    uint64_t t = 5000000;
    for (int i = 0; i < 700; i++)
        ig_stats_flip(&s, t += 16667);
    CHECK(s.fps_x10 >= 599 && s.fps_x10 <= 601);
    CHECK(s.low1_x10 >= 598 && s.low1_x10 <= 602);
    for (int i = 0; i < 700; i++)
        ig_stats_flip(&s, t += i % 50 == 0 ? 50000 : 16667);
    CHECK(s.low1_x10 >= 198 && s.low1_x10 <= 202);
    CHECK(s.fps_x10 > 500 && s.fps_x10 <= 601);
    CHECK(ig_stats_flip(&s, t += 30000000) == 30000000);
    CHECK(s.fps_x10 == 0 && s.size == 0);
}

static uint32_t pad_buttons(const uint8_t *d)
{
    return (uint32_t)d[0] | (uint32_t)d[1] << 8 | (uint32_t)d[2] << 16 | (uint32_t)d[3] << 24;
}

static void pad_set(uint8_t *d, uint32_t b)
{
    memset(d, 0, IG_PAD_BYTES);
    for (int i = 0; i < 4; i++)
        d[i] = (uint8_t)(b >> (8 * i));
    d[4] = 0x10;
    d[5] = 0xf0;
    d[6] = d[7] = 0x80;
    d[8] = d[9] = 200;
}

static uint32_t pad_feed(ig_pads *p, uint32_t b, uint64_t at, uint32_t *keys)
{
    uint8_t d[IG_PAD_BYTES];
    pad_set(d, b);
    uint32_t k = ig_pad_sample(p, 7, d, at, IG_KEYS_STICKS, 1000, 1);
    if (keys)
        *keys = k;
    return pad_buttons(d);
}

static void test_pad(void)
{
    ig_pads p = {0};
    const uint32_t sticks = IG_PAD_L3 | IG_PAD_R3;
    uint32_t keys;
    CHECK(pad_feed(&p, sticks, 1000, NULL) == sticks);
    CHECK(pad_feed(&p, sticks, 900000, NULL) == sticks && !p.open);
    CHECK(pad_feed(&p, 0, 950000, NULL) == 0);
    CHECK(pad_feed(&p, sticks | IG_PAD_CROSS, 1000000, NULL) == (sticks | IG_PAD_CROSS));
    CHECK(pad_feed(&p, sticks | IG_PAD_CROSS, 2000000, &keys) == 0 && p.open && keys == 0);
    CHECK(pad_feed(&p, sticks | IG_PAD_CROSS, 5000000, &keys) == 0 && p.open && keys == 0);
    CHECK(pad_feed(&p, 0, 5010000, &keys) == 0 && keys == 0);
    CHECK(pad_feed(&p, IG_PAD_DOWN, 5020000, &keys) == 0 && keys == IG_KEY_DOWN);
    CHECK(pad_feed(&p, IG_PAD_DOWN, 5200000, &keys) == 0 && keys == 0);
    CHECK(pad_feed(&p, IG_PAD_DOWN, 5420000, &keys) == 0 && keys == IG_KEY_DOWN);
    CHECK(pad_feed(&p, IG_PAD_DOWN, 5530000, &keys) == 0 && keys == IG_KEY_DOWN);
    CHECK(pad_feed(&p, IG_PAD_CIRCLE, 5540000, &keys) == 0 && keys == IG_KEY_BACK);
    p.open = 0;
    CHECK(pad_feed(&p, IG_PAD_CIRCLE | IG_PAD_L1, 5550000, &keys) == 0 && keys == 0);
    CHECK(pad_feed(&p, IG_PAD_CIRCLE | IG_PAD_R1, 5560000, NULL) == IG_PAD_R1);
    CHECK(pad_feed(&p, 0, 5570000, NULL) == 0);
    CHECK(pad_feed(&p, IG_PAD_CIRCLE, 5580000, NULL) == IG_PAD_CIRCLE);
    uint8_t d[IG_PAD_BYTES];
    pad_set(d, IG_PAD_L2);
    ig_pad_neutral(d);
    CHECK(pad_buttons(d) == 0 && d[4] == 0x80 && d[5] == 0x80 && d[8] == 0 && d[9] == 0);
    ig_pads q = {0};
    for (int64_t t = 0; t <= 3000000; t += 10000) {
        pad_set(d, sticks);
        ig_pad_sample(&q, 1, d, 1 + (uint64_t)t, IG_KEYS_STICKS, 1000, 0);
    }
    CHECK(!q.open && pad_buttons(d) == sticks);
}

static void test_pads(void)
{
    ig_pads p = {0};
    uint8_t d[IG_PAD_BYTES];
    uint32_t keys;
    uint64_t at = 1000000;
    pad_feed(&p, IG_PAD_L3 | IG_PAD_R3, 100000000, &keys);
    for (int i = 0; i < 3; i++)
        pad_feed(&p, IG_PAD_L3 | IG_PAD_R3, at + (uint64_t)i * 600000, &keys);
    CHECK(p.open);
    p = (ig_pads){0};
    for (int32_t h = 1; h <= 40; h++, at += 6000000) {
        pad_set(d, IG_PAD_L3 | IG_PAD_R3);
        ig_pad_sample(&p, h, d, at, IG_KEYS_STICKS, 500, 1);
        ig_pad_sample(&p, h, d, at + 600000, IG_KEYS_STICKS, 500, 1);
        CHECK(p.open);
        d[0x34] = 2;
        ig_pad_neutral(d);
        CHECK(d[0x34] == 0);
        ig_pad_forget(&p);
        pad_feed(&p, 0, at + 700000, &keys);
        pad_set(d, 0);
        ig_pad_sample(&p, h, d, at + 800000, IG_KEYS_STICKS, 500, 1);
    }
}

static void test_menu(void)
{
    ig_menu m = {0};
    ig_settings s;
    ig_settings_defaults(&s);
    CHECK(ig_menu_key(&m, &s, IG_KEY_OK) == IG_MENU_CHANGED && !s.hud);
    CHECK(ig_menu_key(&m, &s, IG_KEY_DOWN) == IG_MENU_MOVED && m.row == 1);
    CHECK(ig_menu_key(&m, &s, IG_KEY_OK) & IG_MENU_MOVED && m.page == IG_PAGE_READINGS && m.row == 0);
    CHECK(ig_menu_key(&m, &s, IG_KEY_OK) == IG_MENU_CHANGED && !(s.readings & 1));
    CHECK(ig_menu_key(&m, &s, IG_KEY_UP) == IG_MENU_MOVED && m.row == IG_R_COUNT - 1);
    CHECK(ig_menu_key(&m, &s, IG_KEY_BACK) == IG_MENU_MOVED && m.page == IG_PAGE_MAIN && m.row == 1);
    ig_menu_key(&m, &s, IG_KEY_DOWN);
    CHECK(ig_menu_key(&m, &s, IG_KEY_LEFT) == IG_MENU_CHANGED && s.position == IG_TOP);
    ig_menu_key(&m, &s, IG_KEY_DOWN);
    for (int i = 0; i < 20; i++)
        ig_menu_key(&m, &s, IG_KEY_RIGHT);
    CHECK(s.opacity == IG_OPACITY_MAX && ig_menu_key(&m, &s, IG_KEY_RIGHT) == 0);
    CHECK(ig_menu_key(&m, &s, IG_KEY_OK) == IG_MENU_CHANGED && s.opacity == IG_OPACITY_MIN);
    CHECK(ig_menu_key(&m, &s, IG_KEY_BACK) == IG_MENU_CLOSE);
    for (int i = 0; i < 3000; i++) {
        ig_menu_key(&m, &s, 1u << (i * 7 % 5 + (i % 11 == 0)));
        ig_settings fixed = s;
        ig_settings_fix(&fixed);
        CHECK(ig_settings_same(&fixed, &s) && m.row < IG_R_COUNT);
    }
    ig_settings wild = {9, 0xffffffffu, 7, 1000, 3, 44, 1, 5};
    ig_settings_fix(&wild);
    CHECK(wild.hud == 1 && wild.readings == IG_R_ALL && wild.position == IG_BOTTOM && wild.opacity == 100 && wild.size == 80 && wild.shortcut == 0 &&
          wild.hold_ms == 500);
}

static ig_font g_font;

static void test_draw(void)
{
    static ig_font other;
    static const uint32_t screens[][2] = {{1280, 720}, {1920, 1080}, {2560, 1440}, {3840, 2160}};
    for (int lang = 0; lang < IG_LANG_COUNT; lang++)
        for (int k = 0; k < 4; k++)
            for (int page = 0; page < 3; page++) {
                uint32_t w, h;
                ig_view v = {.language = (uint32_t)lang, .fps_x10 = 1200, .low1_x10 = 988, .free_mb = 1200, .sensors = {100, 101, 99, 2230, 210, 100}};
                ig_settings_defaults(&v.settings);
                v.settings.readings = IG_R_ALL;
                v.settings.size = k % 2 ? 150 : 80;
                v.menu.page = page == 2;
                v.menu.row = 3;
                if (page)
                    ig_menu_box(screens[k][1], &w, &h);
                else
                    ig_strip_box(screens[k][0], screens[k][1], v.settings.size, &w, &h);
                CHECK(w % 8 == 0 && h % 8 == 0 && w <= screens[k][0] && h <= screens[k][1]);
                uint32_t *whole = malloc((size_t)w * h * 4), *bands = malloc((size_t)w * h * 4);
                memset(whole, 0x5a, (size_t)w * h * 4);
                memset(bands, 0xa5, (size_t)w * h * 4);
                ig_canvas c = {whole, (int)w, (int)h, 0, (int)h};
                page ? ig_draw_menu(&g_font, &c, &v) : ig_draw_strip(&g_font, &c, &v, screens[k][1]);
                for (uint32_t y = 0; y < h; y += 7) {
                    ig_canvas b = {bands, (int)w, (int)h, (int)y, (int)(y + 7 < h ? y + 7 : h)};
                    page ? ig_draw_menu(&other, &b, &v) : ig_draw_strip(&other, &b, &v, screens[k][1]);
                }
                CHECK(memcmp(whole, bands, (size_t)w * h * 4) == 0);
                int premultiplied = 1;
                for (size_t i = 0; i < (size_t)w * h; i++)
                    premultiplied &= (whole[i] & 255) <= whole[i] >> 24 && (whole[i] >> 8 & 255) <= whole[i] >> 24 && (whole[i] >> 16 & 255) <= whole[i] >> 24;
                CHECK(premultiplied);
                free(whole);
                free(bands);
            }
}

#define SCREEN_W 1280u
#define SCREEN_H 720u
#define RING_WORDS 65536u

static struct {
    uint8_t *screen[3];
    uint32_t *ring;
    ig_command_buffer cb;
    ig_video_attribute attr;
    ig_video_buffer buf[3];
    uint32_t buttons;
    int flips;
    int nops;
    int no_room;
    int64_t room_words;
    uint32_t held;
    int stall;
    int allocs;
    uint32_t extra;
    uint64_t room;
    uint8_t *direct;
} game;

static uint64_t fake_flip(uint64_t dcb, uint64_t handle, uint64_t index, uint64_t mode, uint64_t arg, uint64_t rest)
{
    game.flips++;
    return dcb == (uint64_t)(uintptr_t)&game.cb && handle == 3 && mode == 1 ? index + arg + rest : 99;
}

static uint64_t fake_register(uint64_t handle, uint64_t set, uint64_t start, uint64_t buffers, uint64_t count, uint64_t attribute, uint64_t a7, uint64_t a8)
{
    return handle && !set && !start && buffers && count && attribute && a7 == 7 && a8 == 8 ? 0 : 0x80290000u;
}

static int32_t fake_pad_state(int32_t handle, void *data)
{
    pad_set(data, game.buttons);
    return handle == 7 ? 0 : -1;
}

static int32_t fake_pad_read(int32_t handle, void *data, int32_t count)
{
    for (int i = 0; i < 2 && i < count; i++)
        pad_set((uint8_t *)data + i * IG_PAD_BYTES, game.buttons);
    return handle == 7 ? (count < 2 ? count : 2) : -1;
}

static uint32_t *fake_nop(void *cb, uint32_t count)
{
    ig_command_buffer *c = cb;
    game.nops++;
    if (game.no_room)
        return NULL;
    uint32_t *at = c->up;
    c->up += count + game.extra;
    return at;
}

static int32_t fake_alloc(int64_t from, int64_t to, uint64_t bytes, uint64_t align, int32_t type, int64_t *phys)
{
    if (from != 0 || to != 0x300000000ll || type != 12 || align != 0x20000 || bytes % align)
        return -1;
    game.direct = aligned_alloc(align, bytes);
    memset(game.direct, 0xcc, bytes);
    *phys = 0x1000000;
    game.allocs++;
    return 0;
}

static int32_t fake_map(void **at, uint64_t bytes, int32_t prot, int32_t flags, int64_t phys, uint64_t align)
{
    *at = game.direct;
    return bytes && prot == 0x33 && !flags && phys == 0x1000000 && align ? 0 : -1;
}

static int32_t fake_release(int64_t phys, uint64_t bytes)
{
    return phys && bytes ? 0 : -1;
}

static int32_t fake_avail(int64_t from, int64_t to, uint64_t align, int64_t *at, uint64_t *bytes)
{
    *at = 0;
    *bytes = game.room;
    return from == 0 && to == 0x300000000ll && align ? 0 : -1;
}

static uint64_t fake_size(void)
{
    return 0x300000000ull;
}

static void inbox(uint32_t enabled, uint32_t revision, const ig_settings *s)
{
    static uint32_t seq;
    ig_inbox in = {.seq = ++seq, .enabled = enabled, .revision = revision, .settings = *s, .sensors = {40, 60, 55, 2000, 150, 30}};
    in.sum = ig_sum(&in, offsetof(ig_inbox, sum));
    ig_block.inbox = in;
}

static void game_start(void)
{
    ig_settings s;
    ig_settings_defaults(&s);
    size_t bytes = (size_t)ig_tiled_bytes(SCREEN_W, SCREEN_H);
    game.attr = (ig_video_attribute){.width = SCREEN_W, .height = SCREEN_H, .format = FORMAT_RGBA8};
    for (int i = 0; i < 3; i++) {
        game.screen[i] = aligned_alloc(0x10000, bytes);
        memset(game.screen[i], 0x40, bytes);
        game.buf[i].data = (uint64_t)(uintptr_t)game.screen[i];
    }
    game.ring = calloc(RING_WORDS, 4);
    game.room = 1ull << 30;
    ig_block = (ig_shared){.magic = IG_MAGIC, .abi = IG_ABI, .bytes = sizeof(ig_shared), .tsc_hz = 1};
    ig_block.calls = (ig_calls){
        .flip = (uint64_t)(uintptr_t)fake_flip,
        .register_buffers = (uint64_t)(uintptr_t)fake_register,
        .pad_read = (uint64_t)(uintptr_t)fake_pad_read,
        .pad_state = (uint64_t)(uintptr_t)fake_pad_state,
        .cb_nop = (uint64_t)(uintptr_t)fake_nop,
        .alloc_direct = (uint64_t)(uintptr_t)fake_alloc,
        .map_direct = (uint64_t)(uintptr_t)fake_map,
        .release_direct = (uint64_t)(uintptr_t)fake_release,
        .avail_direct = (uint64_t)(uintptr_t)fake_avail,
        .direct_size = (uint64_t)(uintptr_t)fake_size,
    };
    inbox(1, 1, &s);
}

static uint64_t game_register(void)
{
    return ig_hook_register(3, 0, 0, (uint64_t)(uintptr_t)game.buf, 3, (uint64_t)(uintptr_t)&game.attr, 7, 8);
}

static void dispatch(const uint32_t *sh, uint32_t groups_x, uint32_t groups_y)
{
    const uint32_t *u = &sh[(0xb900 - 0xb000) / 4];
    uint64_t code = (uint64_t)sh[(0xb834 - 0xb000) / 4] << 40 | (uint64_t)sh[(0xb830 - 0xb000) / 4] << 8;
    uint8_t *to = (uint8_t *)(uintptr_t)((uint64_t)(u[1] & 0xff) << 40 | (uint64_t)u[0] << 8);
    const uint32_t *from = (const uint32_t *)(uintptr_t)((uint64_t)(u[9] & 0xffff) << 32 | u[8]);
    uint32_t want[IG_CODE_WORDS], w = ((u[1] >> 30) | (u[2] & 0xfff) << 2) + 1, h = (u[2] >> 14 & 0x3fff) + 1;
    ig_shader(want);
    CHECK(code % 256 == 0 && memcmp((const void *)(uintptr_t)code, want, sizeof(want)) == 0);
    CHECK(w == SCREEN_W && h == SCREEN_H && (u[1] >> 20 & 0x1ff) == 56 && (u[3] >> 20 & 31) == 27 && u[9] >> 16 == 4);
    CHECK(groups_x * 8 == u[14] && groups_x * groups_y * 64 == u[10] && u[12] + groups_x * 8 <= w && u[13] + groups_y * 8 <= h);
    CHECK(sh[(0xb81c - 0xb000) / 4] == 8 && sh[(0xb820 - 0xb000) / 4] == 8 && sh[(0xb824 - 0xb000) / 4] == 1);
    for (uint32_t y = 0; y < groups_y * 8; y++)
        for (uint32_t x = 0; x < groups_x * 8; x++) {
            uint32_t s = from[y * u[14] + x], *d = (uint32_t *)(void *)(to + ig_tiled_offset(w, u[12] + x, u[13] + y)), out = *d & 0xff000000u;
            for (int k = 0; k < 24 && s >> 24; k += 8)
                out |= ((s >> k & 255) + ((*d >> k & 255) * (255 - (s >> 24)) + 127) / 255) << k;
            if (s >> 24)
                *d = out;
        }
}

static int gpu_run(void)
{
    static uint32_t sh[1024];
    int dispatches = 0;
    const uint32_t *p = game.ring, *end = game.cb.up;
    while (p < end) {
        uint32_t head = *p, n = (head >> 16 & 0x3fff) + 1, op = head >> 8 & 255;
        if (head == 0xffff1000u) {
            p++;
            continue;
        }
        if (head >> 30 != 3 || p + 1 + n > end) {
            CHECK(game.extra > 1);
            return -1;
        }
        if (op == 0x76) {
            for (uint32_t i = 1; i < n; i++)
                sh[p[1] + i - 1] = p[i + 1];
        } else if (op == 0x15) {
            dispatch(sh, p[1], p[2]);
            dispatches++;
        } else if (op == 0x49) {
            CHECK(n == 7);
            if (!game.stall)
                *(uint32_t *)(uintptr_t)((uint64_t)p[4] << 32 | p[3]) = p[5];
        } else if (op == 0x93) {
            CHECK(n == 8 && (game.stall || *(uint32_t *)(uintptr_t)((uint64_t)p[3] << 32 | p[2]) == p[4]));
        } else {
            CHECK(op == 0x46);
        }
        p += 1 + n;
    }
    return dispatches;
}

static int frame(uint32_t us)
{
    static uint32_t index;
    game.cb = (ig_command_buffer){.bottom = game.ring, .top = game.ring + RING_WORDS, .up = game.ring, .down = game.ring + (game.room_words ? game.room_words : RING_WORDS), .held = game.held};
    index = (index + 1) % 3;
    g_clock += us;
    CHECK(ig_hook_flip((uint64_t)(uintptr_t)&game.cb, 3, index, 1, 5, 0) == index + 5);
    return gpu_run();
}

static int frames(int n)
{
    int last = 0;
    for (int i = 0; i < n; i++)
        last = frame(16667);
    return last;
}

static ig_outbox outbox(void)
{
    frame(300000);
    CHECK(ig_outbox_ok(&ig_block.outbox));
    return ig_block.outbox;
}

static uint32_t pixel(int screen, uint32_t x, uint32_t y)
{
    return *(uint32_t *)(void *)(game.screen[screen] + ig_tiled_offset(SCREEN_W, x, y));
}

static uint32_t pad(uint32_t buttons)
{
    uint8_t d[IG_PAD_BYTES];
    game.buttons = buttons;
    CHECK(ig_hook_pad_state(7, d) == 0);
    return pad_buttons(d);
}

static void case_draws(void)
{
    game_start();
    CHECK(frames(5) == 0 && ig_block.outbox.state == IG_WAITING);
    CHECK(game_register() == 0 && !game.allocs);
    CHECK(frames(1) == 1 && game.allocs == 1);
    CHECK(game_register() == 0 && frames(30) == 1 && game.allocs == 1);
    ig_outbox o = outbox();
    CHECK(o.state == IG_READY && o.width == SCREEN_W && o.height == SCREEN_H && o.buffers == 3 && o.format == FORMAT_RGBA8 && o.drawn > 10);
    CHECK(frames(100) == 1);
    CHECK(ig_block.outbox.fps_x10 > 590 && ig_block.outbox.fps_x10 < 610);
    CHECK(pixel(0, 640, 100) == 0x40404040u && pixel(0, 1200, 719) != 0x40404040u && pixel(0, 640, 680) == 0x40404040u);
    ig_settings s = o.settings;
    s.position = IG_TOP;
    inbox(1, 2, &s);
    for (int i = 0; i < 3; i++)
        memset(game.screen[i], 0x40, (size_t)ig_tiled_bytes(SCREEN_W, SCREEN_H));
    CHECK(frames(20) == 1 && pixel(1, 1200, 2) != 0x40404040u && pixel(1, 1200, 719) == 0x40404040u);
    s.hud = 0;
    inbox(1, 3, &s);
    CHECK(frames(5) == 0);
    s.hud = 1;
    inbox(1, 4, &s);
    CHECK(frames(20) == 1);
    inbox(0, 4, &s);
    CHECK(frames(5) == 0 && outbox().state == IG_DISABLED);
    inbox(1, 4, &s);
    ig_block.inbox.sum ^= 1;
    CHECK(frames(5) == 0);
}

static void hold_menu(void)
{
    for (int i = 0; i < 70; i++) {
        frame(16667);
        pad(IG_PAD_L3 | IG_PAD_R3);
    }
    frame(16667);
    pad(0);
}

static void case_menu(void)
{
    game_start();
    game_register();
    frames(30);
    CHECK(pad(IG_PAD_CROSS) == IG_PAD_CROSS);
    hold_menu();
    CHECK(frames(12) == 2 && outbox().menu_open);
    frames(3);
    CHECK(pad(IG_PAD_CROSS) == 0);
    CHECK(pad(0) == 0);
    ig_outbox o = outbox();
    CHECK(o.revision == 2 && !o.settings.hud);
    CHECK(frames(12) == 1);
    ig_settings s = o.settings;
    s.opacity = 50;
    inbox(1, 2, &s);
    CHECK(outbox().settings.opacity == 80);
    inbox(1, 3, &s);
    o = outbox();
    CHECK(o.settings.opacity == 50 && o.revision == 3);
    frame(16667);
    CHECK(pad(IG_PAD_CIRCLE) == 0);
    CHECK(pad(IG_PAD_CIRCLE) == 0 && !outbox().menu_open);
    CHECK(pad(IG_PAD_CIRCLE | IG_PAD_CROSS) == IG_PAD_CROSS);
    CHECK(pad(0) == 0 && pad(IG_PAD_CIRCLE) == IG_PAD_CIRCLE);
    pad(0);
    hold_menu();
    CHECK(outbox().menu_open);
    g_clock += 700000;
    CHECK(pad(IG_PAD_CROSS) == 0 && pad(0) == 0 && pad(IG_PAD_CROSS) == IG_PAD_CROSS);
    uint8_t two[2 * IG_PAD_BYTES];
    game.buttons = IG_PAD_UP;
    CHECK(ig_hook_pad_read(7, two, 2) == 2 && pad_buttons(two + IG_PAD_BYTES) == IG_PAD_UP);
    CHECK(ig_hook_pad_read(8, two, 2) == -1);
}

static void case_rest(void)
{
    game_start();
    game_register();
    frames(30);
    hold_menu();
    CHECK(frame(60000000) == 0);
    CHECK(frames(100) == 0 && ig_block.outbox.state == IG_QUIET && !ig_block.outbox.menu_open);
    CHECK(pad(0) == 0 && pad(IG_PAD_CROSS) == IG_PAD_CROSS);
    CHECK(frames(60) == 1 && ig_block.outbox.state == IG_READY);
}

static void case_stall(void)
{
    game_start();
    game_register();
    frames(30);
    game.stall = 1;
    CHECK(frames(120) == 1);
    CHECK(frames(100) == 0 && outbox().why == IG_WHY_GPU);
    game.stall = 0;
    game_register();
    CHECK(frames(30) == 0 && outbox().state == IG_REFUSED);
}

static void case_commands(void)
{
    game_start();
    game_register();
    game.extra = 1;
    CHECK(frames(30) == 1);
    game.extra = 0;
    game.no_room = 1;
    CHECK(frames(10) == 0 && outbox().state == IG_READY);
    game.no_room = 0;
    CHECK(frames(2) == 1);
    game.no_room = 1;
    CHECK(frames(80) == 0 && outbox().why == IG_WHY_COMMANDS);
    int nops = game.nops;
    frames(10);
    CHECK(game.nops == nops);
}

static void case_room(void)
{
    game_start();
    game_register();
    CHECK(frames(30) == 1);
    int64_t used = game.cb.up - game.cb.bottom;
    CHECK(used > 50 && used < 400);
    int nops = game.nops;
    game.room_words = used + 255;
    CHECK(frames(20) == 0 && game.nops == nops && outbox().state == IG_READY && outbox().skipped >= 20);
    game.room_words = used + 1 + 256;
    CHECK(frames(5) == 1 && game.nops > nops);
    game.held = 64;
    nops = game.nops;
    CHECK(frames(5) == 0 && game.nops == nops);
    game.room_words += 64;
    CHECK(frames(5) == 1 && outbox().state == IG_READY);
}

static void case_daemon_gone(void)
{
    game_start();
    game_register();
    ig_settings s;
    ig_settings_defaults(&s);
    frames(30);
    hold_menu();
    CHECK(frames(12) == 2 && pad(IG_PAD_DOWN) == 0);
    pad(0);
    CHECK(frames(400) == 2 && pad(IG_PAD_DOWN) == 0);
    pad(0);
    CHECK(frames(200) == 0 && pad(0) == 0 && pad(IG_PAD_CROSS) == IG_PAD_CROSS && !outbox().menu_open && outbox().state == IG_DISABLED);
    hold_menu();
    CHECK(!outbox().menu_open);
    inbox(1, 9, &s);
    CHECK(frames(30) == 1 && !outbox().menu_open && outbox().state == IG_READY);
}

static void case_clock_back(void)
{
    game_start();
    g_clock = 900000000;
    game_register();
    frames(200);
    hold_menu();
    CHECK(frames(12) == 2);
    g_clock = 5000000;
    CHECK(frame(0) == 0);
    CHECK(pad(0) == 0 && pad(IG_PAD_CROSS) == IG_PAD_CROSS);
    pad(0);
    CHECK(frames(100) == 0 && ig_block.outbox.state == IG_QUIET && !ig_block.outbox.menu_open);
    int drawn = 0;
    uint32_t seq = ig_block.outbox.seq;
    for (int i = 0; i < 200; i++)
        drawn += frame(16667);
    CHECK(drawn > 150 && ig_block.outbox.seq > seq + 8 && ig_block.outbox.state == IG_READY);
    CHECK(ig_block.outbox.fps_x10 > 590 && ig_block.outbox.fps_x10 < 610);
    hold_menu();
    CHECK(frames(12) == 2 && outbox().menu_open);
    g_clock -= 500;
    CHECK(frame(0) == 2);
}

static void case_off(void)
{
    ig_settings s;
    game_start();
    ig_settings_defaults(&s);
    inbox(0, 1, &s);
    game_register();
    hold_menu();
    CHECK(frames(200) == 0 && !game.allocs && !game.nops && outbox().state == IG_DISABLED && !outbox().menu_open);
    CHECK(pad(IG_PAD_L3 | IG_PAD_R3) == (IG_PAD_L3 | IG_PAD_R3));
    inbox(1, 1, &s);
    CHECK(frames(30) == 1 && game.allocs == 1);
}

static void case_bad_layout(void)
{
    game_start();
    game_register();
    game.extra = 3;
    frames(30);
    CHECK(outbox().why == IG_WHY_COMMANDS);
}

static void case_format(void)
{
    game_start();
    game.attr.format = 0x8100070421000000ull;
    CHECK(game_register() == 0);
    CHECK(frames(30) == 0);
    ig_outbox o = outbox();
    CHECK(o.state == IG_REFUSED && o.why == IG_WHY_FORMAT && o.format == game.attr.format && !game.allocs && !game.nops);
    game.attr.format = FORMAT_BGRA8;
    game_register();
    CHECK(frames(30) == 1 && outbox().state == IG_READY);
}

static void case_memory(void)
{
    game_start();
    game.room = 16 << 20;
    game_register();
    CHECK(frames(30) == 0 && outbox().why == IG_WHY_MEMORY && !game.allocs);
}

static void case_late(void)
{
    game_start();
    CHECK(frames(320) == 0 && outbox().why == IG_WHY_LATE && !game.nops);
    CHECK(pad(IG_PAD_L3 | IG_PAD_R3) == (IG_PAD_L3 | IG_PAD_R3));
}

static void in_child(void (*fn)(void))
{
    fflush(NULL);
    int pipes[2], got[2] = {0, 1};
    if (pipe(pipes) != 0)
        abort();
    pid_t pid = fork();
    if (pid == 0) {
        checks = fails = 0;
        fn();
        got[0] = checks;
        got[1] = fails;
        _exit(write(pipes[1], got, sizeof(got)) == sizeof(got) ? 0 : 1);
    }
    close(pipes[1]);
    if (read(pipes[0], got, sizeof(got)) != sizeof(got))
        fprintf(stderr, "a case ended early\n");
    close(pipes[0]);
    waitpid(pid, NULL, 0);
    checks += got[0];
    fails += got[1];
}

#define MEM_BYTES (2u << 20)
#define DATA_AT 0x40000u
#define DATA_BYTES 0x24000u
#define MAP_AT 0x100000u
#define CODE_AT (MAP_AT + IG_PAGE)
#define PAGES (MEM_BYTES / IG_PAGE)

static struct {
    uint8_t mem[MEM_BYTES];
    uint8_t first[MEM_BYTES];
    int prot;
    int page[PAGES];
    int refused;
    int not_ready;
    int silent;
    int sticky;
    uint64_t short_at;
    uint32_t map_pages;
    int held;
    int holds;
    int maps;
    int unmaps;
    int fail_at;
    int calls;
    int stuck;
    const char *missing;
    int hold_rc;
} box;

static int broken(void)
{
    return ++box.calls == box.fail_at || (box.stuck && box.calls >= box.fail_at);
}

static int box_target(void *ctx, ig_target *out)
{
    (void)ctx;
    *out = (ig_target){DATA_AT, DATA_BYTES};
    return 0;
}

static const char *const g_names[] = {"sceAgcDcbSetFlip", "sceVideoOutRegisterBuffers2", "scePadRead", "scePadReadState"};

static uint64_t box_symbol(void *ctx, const char *library, const char *name)
{
    (void)ctx;
    if (box.missing && strcmp(box.missing, name) == 0)
        return 0;
    for (int i = 0; i < 4; i++)
        if (strcmp(name, g_names[i]) == 0)
            return 0x7700000000ull + (uint64_t)i * 64;
    return library[0] ? 0x7800000000ull : 0;
}

static int box_read(void *ctx, uint64_t at, void *buf, size_t bytes)
{
    (void)ctx;
    if (at + bytes > MEM_BYTES || (at <= DATA_AT + 0x8000 && at + bytes > DATA_AT + 0x8000))
        return -1;
    if (at != box.short_at)
        memcpy(buf, box.mem + at, bytes);
    return 0;
}

static int box_held_read(void *ctx, uint64_t at, void *buf, size_t bytes)
{
    CHECK(box.held);
    return broken() ? -1 : box_read(ctx, at, buf, bytes);
}

static int box_held_write(void *ctx, uint64_t at, const void *buf, size_t bytes)
{
    (void)ctx;
    CHECK(box.held && at + bytes <= MEM_BYTES);
    if (broken())
        return -1;
    CHECK(at >= MAP_AT || (at >= DATA_AT && box.prot & 2 && bytes == 8));
    memcpy(box.mem + at, buf, bytes);
    return 0;
}

static int box_hold(void *ctx)
{
    (void)ctx;
    box.holds++;
    box.held = box.hold_rc == 0;
    return box.hold_rc;
}

static int box_ready(void *ctx)
{
    (void)ctx;
    return !box.not_ready;
}

static int box_answers(void *ctx)
{
    (void)ctx;
    return box.silent ? -1 : 0;
}

static int box_allowed(void *asker)
{
    CHECK(asker == &box && !box.held);
    return !box.refused;
}

static void box_release(void *ctx)
{
    (void)ctx;
    CHECK(box.held);
    box.held = 0;
}

static int box_map(void *ctx, size_t bytes, uint64_t *at)
{
    (void)ctx;
    if (broken())
        return -1;
    CHECK(MAP_AT + bytes <= MEM_BYTES);
    box.maps++;
    box.map_pages = (uint32_t)((bytes + IG_PAGE - 1) / IG_PAGE);
    for (uint32_t i = 0; i < box.map_pages; i++)
        box.page[MAP_AT / IG_PAGE + i] = 3;
    box.page[MAP_AT / IG_PAGE - 1] = box.page[MAP_AT / IG_PAGE + box.map_pages] = 3;
    *at = MAP_AT;
    return 0;
}

static int box_unmap(void *ctx, uint64_t at, size_t bytes)
{
    (void)ctx;
    if (broken())
        return -1;
    if (box.sticky && at < CODE_AT)
        return 0;
    CHECK(at >= MAP_AT && bytes && at + bytes <= MAP_AT + box.map_pages * IG_PAGE);
    for (uint64_t p = at / IG_PAGE; p < (at + bytes + IG_PAGE - 1) / IG_PAGE; p++)
        box.page[p] = -1;
    if (at >= CODE_AT)
        box.unmaps++;
    return 0;
}

static int box_protection(void *ctx, uint64_t at, size_t bytes)
{
    (void)ctx;
    if ((at >= MAP_AT && box.page[at / IG_PAGE] < 0) || broken())
        return -1;
    return at >= MAP_AT && bytes ? box.page[at / IG_PAGE] : box.prot;
}

static int box_protect(void *ctx, uint64_t at, size_t bytes, int prot)
{
    (void)ctx;
    if (broken())
        return -1;
    CHECK(bytes);
    if (at < MAP_AT) {
        box.prot = prot;
        return 0;
    }
    uint64_t from = at / IG_PAGE, to = from;
    int was = box.page[from];
    while (box.page[from - 1] == was)
        from--;
    while (to < PAGES && box.page[to] == was)
        box.page[to++] = prot;
    while (from < at / IG_PAGE)
        box.page[from++] = prot;
    return 0;
}

static int box_step(void *ctx, uint64_t at, uint64_t *next, uint32_t *value)
{
    (void)ctx;
    if (broken())
        return -1;
    memcpy(value, box.mem + at + 1, 4);
    *next = at + 5;
    return 0;
}

static const ig_ops g_box_ops = {.asker = &box,
                                 .allowed = box_allowed,
                                 .target = box_target,
                                 .symbol = box_symbol,
                                 .read = box_read,
                                 .hold = box_hold,
                                 .ready = box_ready,
                                 .answers = box_answers,
                                 .release = box_release,
                                 .held_read = box_held_read,
                                 .held_write = box_held_write,
                                 .map = box_map,
                                 .unmap = box_unmap,
                                 .protection = box_protection,
                                 .protect = box_protect,
                                 .step = box_step};

static void put64(uint64_t at, uint64_t v)
{
    memcpy(box.mem + at, &v, 8);
}

static uint64_t get64(uint64_t at)
{
    uint64_t v;
    memcpy(&v, box.mem + at, 8);
    return v;
}

static const uint64_t g_slots[] = {DATA_AT + 0x10, DATA_AT + 0x13ff8, DATA_AT + 0x14000, DATA_AT + 0x23ff8};

static void box_reset(void)
{
    memset(&box, 0, sizeof(box));
    for (uint32_t i = 0; i < MAP_AT; i++)
        box.mem[i] = (uint8_t)(i * 13 >> 3);
    for (int i = 0; i < 4; i++)
        put64(g_slots[i], 0x7700000000ull + (uint64_t)i * 64);
    memcpy(box.first, box.mem, sizeof(box.mem));
    box.prot = 1;
    for (uint32_t i = 0; i < PAGES; i++)
        box.page[i] = -1;
}

static int neighbours_ok(void)
{
    return !box.maps || (box.page[MAP_AT / IG_PAGE - 1] == 3 && box.page[MAP_AT / IG_PAGE + box.map_pages] == 3);
}

static ig_inject_state box_inject(ig_inject_result *r)
{
    static uint8_t image[0x9000];
    const ig_head head = {.magic = IG_MAGIC, .abi = IG_ABI, .code_bytes = sizeof(image), .data_at = 0x10000, .data_end = 0x18000, .shared_at = 0x10100,
                          .selftest_at = 0x100, .flip_at = 0x200, .register_at = 0x300, .pad_read_at = 0x400, .pad_state_at = 0x500};
    const uint32_t value = IG_SELFTEST;
    ig_inbox in = {.seq = 1};
    memcpy(image, &head, sizeof(head));
    image[0x100] = 0xb8;
    memcpy(image + 0x101, &value, 4);
    return ig_inject(&g_box_ops, image, sizeof(image), 1000, &in, r);
}

static int untouched(void)
{
    return memcmp(box.mem, box.first, MAP_AT) == 0;
}

static void test_inject(void)
{
    ig_inject_result r;
    box_reset();
    CHECK(box_inject(&r) == IG_INJECT_DONE && !box.held && box.prot == 1 && neighbours_ok());
    CHECK(box.page[CODE_AT / IG_PAGE] == 5 && box.page[CODE_AT / IG_PAGE - 1] == -1 && box.page[CODE_AT / IG_PAGE + 3] == -1 && box.page[CODE_AT / IG_PAGE + 4] == 3);
    CHECK(get64(g_slots[0]) == CODE_AT + 0x200 && get64(g_slots[1]) == CODE_AT + 0x300 && get64(g_slots[2]) == CODE_AT + 0x400 && get64(g_slots[3]) == CODE_AT + 0x500);
    const ig_shared *s = (const ig_shared *)(const void *)(box.mem + r.shared);
    CHECK(s->magic == IG_MAGIC && s->calls.flip == 0x7700000000ull && s->calls.pad_state == 0x77000000c0ull && s->inbox.seq == 1 && s->tsc_hz == 1000);
    int calls = box.calls;
    for (int stuck = 0; stuck < 2; stuck++)
        for (int at = 1; at <= calls; at++) {
            box_reset();
            box.fail_at = at;
            box.stuck = stuck;
            ig_inject_state got = box_inject(&r);
            CHECK(got != IG_INJECT_DONE && !box.held && r.why == IG_WHY_ACCESS);
            CHECK((untouched() || stuck) && neighbours_ok());
            CHECK(stuck || box.prot == 1);
            for (int i = 0; i < 4 && stuck; i++) {
                uint64_t v = get64(g_slots[i]);
                CHECK(v == 0x7700000000ull + (uint64_t)i * 64 || (v == CODE_AT + 0x200 + (uint64_t)i * 0x100 && !box.unmaps) || box.unmaps == 1);
            }
        }
    box_reset();
    put64(g_slots[0], 0x1234);
    CHECK(box_inject(&r) == IG_INJECT_LATER && r.why == IG_WHY_NO_FLIP && !box.holds);
    box_reset();
    put64(g_slots[2], 0);
    CHECK(box_inject(&r) == IG_INJECT_DONE);
    box_reset();
    put64(g_slots[2], 0);
    put64(g_slots[3], 0);
    CHECK(box_inject(&r) == IG_INJECT_LATER && r.why == IG_WHY_NO_PAD && !box.holds);
    box_reset();
    for (int i = 0; i < 5; i++)
        put64(DATA_AT + 0x18000 + (uint64_t)i * 8, 0x7700000000ull);
    CHECK(box_inject(&r) == IG_INJECT_LATER && r.why == IG_WHY_SYMBOLS && strcmp(r.detail, "sceAgcDcbSetFlip") == 0 && !box.holds);
    box_reset();
    box.missing = "sceAgcCbNop";
    CHECK(box_inject(&r) == IG_INJECT_LATER && r.why == IG_WHY_SYMBOLS && strcmp(r.detail, "sceAgcCbNop") == 0);
    box_reset();
    box.hold_rc = 1;
    CHECK(box_inject(&r) == IG_INJECT_LATER && untouched());
    box.hold_rc = -1;
    CHECK(box_inject(&r) == IG_INJECT_REFUSED && untouched() && r.held);
    box_reset();
    box.sticky = 1;
    CHECK(box_inject(&r) == IG_INJECT_REFUSED && untouched() && neighbours_ok() && box.page[MAP_AT / IG_PAGE] == 3);
    box_reset();
    box.short_at = DATA_AT + IG_PAGE;
    CHECK(box_inject(&r) == IG_INJECT_DONE);
    box_reset();
    box.refused = 1;
    CHECK(box_inject(&r) == IG_INJECT_LATER && !r.held && !box.holds && !box.maps);
    box_reset();
    box.silent = 1;
    CHECK(box_inject(&r) == IG_INJECT_LATER && !box.held && !box.maps && untouched());
    box_reset();
    box.not_ready = 1;
    CHECK(box_inject(&r) == IG_INJECT_REFUSED && !box.held && untouched() && box.unmaps == 3);
}

int main(void)
{
    test_shader();
    test_tiles();
    test_surface();
    test_colors();
    test_stats();
    test_pad();
    test_pads();
    test_menu();
    test_draw();
    test_inject();
    in_child(case_draws);
    in_child(case_menu);
    in_child(case_rest);
    in_child(case_stall);
    in_child(case_commands);
    in_child(case_room);
    in_child(case_daemon_gone);
    in_child(case_clock_back);
    in_child(case_off);
    in_child(case_bad_layout);
    in_child(case_format);
    in_child(case_memory);
    in_child(case_late);
    printf("test_ingame: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
