#include "../src/ingame/ig_core.h"
#include "../src/ingame/ig_fg.h"
#include "../src/ingame/ig_gpu.h"
#include "../src/ingame/ig_graph.h"
#include "../src/ingame/ig_pad.h"
#include "../src/ingame/ig_ui.h"

#include <stddef.h>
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
    a.format = 0x8100000022000000ull;
    CHECK(ig_surface_read(&s, b, 3, &a) == IG_WHY_NONE && s.color == IG_COLOR_RGB10);
    ig_image ten = ig_surface_image(&s, b[0].data);
    a.format = FORMAT_PQ;
    CHECK(ig_surface_read(&s, b, 3, &a) == IG_WHY_NONE);
    ig_image pq = ig_surface_image(&s, b[0].data);
    CHECK(memcmp(&ten, &pq, sizeof(ten)) == 0);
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
    ig_convert(px, 4, IG_COLOR_RGB10);
    CHECK(px[0] == 0xff112233u && px[1] == 0x80402010u && px[3] == 0xffffffffu);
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
    CHECK(!s.fg && ig_menu_key(&m, &s, IG_KEY_OK) == IG_MENU_CHANGED && s.fg);
    ig_menu_key(&m, &s, IG_KEY_DOWN);
    CHECK(ig_menu_key(&m, &s, IG_KEY_LEFT) == IG_MENU_CHANGED && s.fg_model == IG_MODEL_4);
    ig_menu_key(&m, &s, IG_KEY_DOWN);
    CHECK(ig_menu_key(&m, &s, IG_KEY_RIGHT) == IG_MENU_CHANGED && s.fg_target == IG_TARGET_60);
    ig_menu_key(&m, &s, IG_KEY_DOWN);
    CHECK(ig_menu_key(&m, &s, IG_KEY_OK) == IG_MENU_CHANGED && !s.hud);
    CHECK(ig_menu_key(&m, &s, IG_KEY_DOWN) == IG_MENU_MOVED && m.row == 4);
    CHECK(ig_menu_key(&m, &s, IG_KEY_OK) & IG_MENU_MOVED && m.page == IG_PAGE_READINGS && m.row == 0);
    CHECK(ig_menu_key(&m, &s, IG_KEY_OK) == IG_MENU_CHANGED && !(s.readings & 1));
    CHECK(ig_menu_key(&m, &s, IG_KEY_UP) == IG_MENU_MOVED && m.row == IG_R_COUNT - 1);
    CHECK(ig_menu_key(&m, &s, IG_KEY_BACK) == IG_MENU_MOVED && m.page == IG_PAGE_MAIN && m.row == 4);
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
        CHECK(ig_settings_same(&fixed, &s) && m.row <= IG_R_COUNT);
    }
    ig_settings wild = {9, 0xffffffffu, 7, 1000, 3, 44, 1, 5, 9, 9};
    ig_settings_fix(&wild);
    CHECK(wild.hud == 1 && wild.readings == IG_R_ALL && wild.position == IG_BOTTOM && wild.opacity == 100 && wild.size == 80 && wild.shortcut == 0 &&
          wild.hold_ms == 500 && wild.fg == 1 && !wild.fg_model && !wild.fg_target);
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
    uint64_t flexible;
    uint64_t flexed;
    uint32_t extra;
    uint64_t room;
    uint8_t *direct[12];
    uint64_t direct_bytes[12];
    uint32_t direct_type;
    int unmaps;
    int releases;
    int refuse_more;
    int registered;
    int register_in_flip;
    uint64_t shown[IG_BUFFERS];
    uint32_t log[16];
    int logged;
    uint32_t added_writes;
    uint32_t copies;
    uint32_t calls;
    float phase[4];
} game;

static struct {
    uint32_t hz;
    uint32_t code;
    uint32_t rate;
    int rate_sets;
    uint32_t queue[64];
    uint64_t queue_at[64];
    uint32_t head;
    uint32_t tail;
    uint32_t held;
    uint32_t screen;
    uint64_t next;
    uint64_t vblanks;
    uint64_t changed_at;
    uint64_t count;
    uint64_t shown_at[4096];
    uint32_t shown[4096];
    int32_t submit_rc;
    int submits;
    int threads;
} tv;

static int tv_uses(uint32_t index)
{
    for (uint32_t i = tv.head; i != tv.tail; i++)
        if (tv.queue[i % 64] == index)
            return 1;
    return tv.screen == index;
}

static void tv_push(uint32_t index)
{
    CHECK(tv.tail - tv.head < 16);
    tv.queue[tv.tail++ % 64] = index;
}

static void tv_show(void)
{
    tv.screen = tv.queue[tv.head++ % 64];
    tv.held = 0;
    tv.shown[tv.count % 4096] = tv.screen;
    tv.shown_at[tv.count++ % 4096] = g_clock;
    tv.changed_at = g_clock;
}

static void tv_run(uint64_t until)
{
    uint64_t slot = 1000000 / (tv.hz ? tv.hz : 60);
    if (!tv.next)
        tv.next = g_clock + slot;
    if (tv.code == 13 && tv.hz != 120) {
        for (; g_clock < until; g_clock += 50) {
            uint64_t pace = ig_fg_pace(g_clock);
            CHECK(pace >= g_clock);
            if (tv.head != tv.tail && g_clock >= tv.changed_at + 8300)
                tv_show();
            else if (g_clock >= tv.next)
                tv.vblanks++, tv.next = g_clock + 20900;
        }
        return;
    }
    while (tv.next <= until) {
        g_clock = tv.next;
        tv.next += slot;
        tv.vblanks++;
        tv.held++;
        if (tv.head != tv.tail && tv.held > tv.rate)
            tv_show();
    }
    g_clock = until;
}

static int32_t fake_flip_status(int32_t handle, uint64_t *v)
{
    memset(v, 0, 128);
    v[0] = tv.count;
    v[6] = (uint64_t)(tv.tail - tv.head) << 32 | (tv.tail - tv.head);
    v[7] = tv.screen;
    return handle == 3 ? 0 : -1;
}

static int32_t fake_flip_pending(int32_t handle)
{
    return handle == 3 ? (int32_t)(tv.tail - tv.head) : -1;
}

static int32_t fake_vblank_status(int32_t handle, uint64_t *v)
{
    v[0] = tv.vblanks;
    return handle == 3 ? 0 : -1;
}

static int32_t fake_resolution_status(int32_t handle, uint64_t *v)
{
    v[2] = tv.code;
    return handle == 3 ? 0 : -1;
}

static int32_t fake_set_rate(int32_t handle, int32_t rate)
{
    CHECK(handle == 3 && rate >= 0 && rate <= 2);
    tv.rate = (uint32_t)rate;
    tv.rate_sets++;
    return 0;
}

static int32_t fake_submit(int32_t handle, int32_t index, int32_t mode, int64_t arg)
{
    CHECK(handle == 3 && mode == 1 && arg == 5 && index >= 0 && index < game.registered);
    tv.submits++;
    if (tv.submit_rc)
        return tv.submit_rc;
    tv_push((uint32_t)index);
    return 0;
}

static int32_t fake_thread(void **out, const void *attr, void *(*fn)(void *), void *arg, const char *name)
{
    CHECK(!attr && fn && !arg && name);
    tv.threads++;
    *out = &tv;
    return 0;
}

static int32_t fake_sleep(uint32_t us)
{
    return us ? 0 : -1;
}

static uint64_t game_register(void);

static uint64_t fake_flip(uint64_t dcb, uint64_t handle, uint64_t index, uint64_t mode, uint64_t arg, uint64_t rest)
{
    game.flips++;
    if (game.logged < 16)
        game.log[game.logged++] = (uint32_t)index;
    if (game.register_in_flip) {
        game.register_in_flip = 0;
        game_register();
    }
    return dcb == (uint64_t)(uintptr_t)&game.cb && handle == 3 && mode == 1 ? index + arg + rest : 99;
}

static uint64_t fake_register(uint64_t handle, uint64_t set, uint64_t start, uint64_t buffers, uint64_t count, uint64_t attribute, uint64_t a7, uint64_t a8)
{
    const ig_video_buffer *b = (const ig_video_buffer *)(uintptr_t)buffers;
    if (!handle || set || start || !buffers || !count || !attribute || a7 != 7 || a8 != 8 || (game.refuse_more && count > 3))
        return 0x80290000u;
    game.registered = (int)count;
    for (uint64_t i = 0; i < count; i++)
        game.shown[i] = b[i].data;
    return 0;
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
    CHECK(game.allocs < 12);
    game.direct_bytes[game.allocs] = bytes;
    *phys = 0x1000000ll * ++game.allocs;
    return 0;
}

static int32_t fake_map(void **at, uint64_t bytes, int32_t prot, int32_t flags, int64_t phys, uint64_t align)
{
    uint32_t i = (uint32_t)(phys >> 24) - 1;
    if (i > 11 || bytes != game.direct_bytes[i] || prot != 0x33 || flags || !align)
        return -1;
    void *want = *at;
    game.direct[i] = want ? mmap(want, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) : aligned_alloc(align, bytes);
    if (game.direct[i] == MAP_FAILED)
        return -1;
    memset(game.direct[i], 0xcc, bytes);
    *at = game.direct[i];
    return 0;
}

static int32_t fake_map_flexible(void **at, uint64_t bytes, int32_t prot, int32_t flags)
{
    if (*at || prot != 0x33 || flags || bytes > game.flexible)
        return -1;
    game.flexed += bytes;
    *at = (uint8_t *)aligned_alloc(0x40000, (bytes + 0x7ffff) & ~0x3ffffull) + 0x4000;
    return 0;
}

static int32_t fake_unmap(void *at, uint64_t bytes)
{
    game.unmaps++;
    return at && bytes ? 0 : -1;
}

static int32_t fake_release(int64_t phys, uint64_t bytes)
{
    game.releases++;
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

static ig_inbox g_inbox;

static void inbox(uint32_t enabled, uint32_t revision, const ig_settings *s)
{
    static uint32_t seq;
    ig_inbox in = g_inbox;
    in.seq = ++seq;
    in.enabled = enabled;
    in.revision = revision;
    in.settings = *s;
    in.sensors = (ig_sensors){40, 60, 55, 2000, 150, 30};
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
        .flip_rate = (uint64_t)(uintptr_t)fake_set_rate,
        .flip_pending = (uint64_t)(uintptr_t)fake_flip_pending,
        .flip_status = (uint64_t)(uintptr_t)fake_flip_status,
        .map_flexible = (uint64_t)(uintptr_t)fake_map_flexible,
    };
    inbox(1, 1, &s);
}

static uint64_t game_register(void)
{
    return ig_hook_register(3, 0, 0, (uint64_t)(uintptr_t)game.buf, 3, (uint64_t)(uintptr_t)&game.attr, 7, 8);
}

static uint8_t *image_of(const uint32_t *d, uint32_t *w, uint32_t *h)
{
    *w = ((d[1] >> 30) | (d[2] & 0xfff) << 2) + 1;
    *h = (d[2] >> 14 & 0x3fff) + 1;
    return (uint8_t *)(uintptr_t)((uint64_t)(d[1] & 0xff) << 40 | (uint64_t)d[0] << 8);
}

static void free_to_write(const uint8_t *to)
{
    for (int i = 3; i < game.registered; i++)
        CHECK(game.shown[i] != (uint64_t)(uintptr_t)to || !tv_uses((uint32_t)i));
}

#define CODE_REAL 0xabc00001u
#define CODE_ADDED 0xabc00002u

static int other_dispatch(uint32_t code, const uint32_t *u, uint32_t groups_x, uint32_t groups_y)
{
    uint32_t want[IG_CODE_WORDS], w, h, w2, h2;
    ig_copy_shader(want);
    if (code == want[6] && u[12] >> 28 == 0 && (u[11] >> 28) == 9) {
        const uint8_t *from = image_of(u, &w, &h);
        uint8_t *to = image_of(u + 8, &w2, &h2);
        CHECK(w == SCREEN_W && h == SCREEN_H && w2 == w && h2 == h && groups_x == w / 8 && groups_y == h / 8);
        free_to_write(to);
        memcpy(to, from, (size_t)ig_tiled_bytes(w, h));
        game.copies++;
        return 1;
    }
    if (code != CODE_REAL && code != CODE_ADDED)
        return 0;
    const uint8_t *table = (const uint8_t *)(uintptr_t)((uint64_t)IG_SHADER_WINDOW << 32 | u[0]);
    if (code == CODE_REAL) {
        CHECK(image_of((const uint32_t *)(const void *)table, &w, &h) && w == 64 && h == 64);
        return 1;
    }
    const float *block = (const float *)(uintptr_t)(*(const uint64_t *)(const void *)table & 0xffffffffffffull);
    const uint32_t *newer = (const uint32_t *)(const void *)image_of((const uint32_t *)(const void *)(table + 16), &w, &h);
    const uint32_t *older = (const uint32_t *)(const void *)image_of((const uint32_t *)(const void *)(table + 64), &w, &h);
    uint32_t *to = (uint32_t *)(void *)image_of((const uint32_t *)(const void *)(table + 112), &w, &h);
    CHECK(w == SCREEN_W && h == SCREEN_H && block[1] > 0 && block[1] < 1);
    free_to_write((const uint8_t *)to);
    game.phase[game.added_writes++ % 4] = block[1];
    for (uint64_t i = 0; i < ig_tiled_bytes(w, h) / 4; i++) {
        float mix = (float)(older[i] & 255) + ((float)(newer[i] & 255) - (float)(older[i] & 255)) * block[1];
        to[i] = 0x01010101u * (uint32_t)(mix + 0.5f);
    }
    return 1;
}

static void dispatch(const uint32_t *sh, uint32_t groups_x, uint32_t groups_y)
{
    uint32_t w0, h0;
    const uint32_t *u = &sh[(0xb900 - 0xb000) / 4];
    uint64_t code = (uint64_t)sh[(0xb834 - 0xb000) / 4] << 40 | (uint64_t)sh[(0xb830 - 0xb000) / 4] << 8;
    const uint32_t *words = (const uint32_t *)(uintptr_t)code;
    if (other_dispatch(words[0] >> 20 == 0xabc ? words[0] : words[6], u, groups_x, groups_y))
        return;
    uint8_t *to = image_of(u, &w0, &h0);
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

static int gpu_words(const uint32_t *p, const uint32_t *end, int depth)
{
    static uint32_t sh[1024];
    int dispatches = 0;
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
        } else if (op == 0x3f) {
            CHECK(n == 3 && !depth && p[3] >> 20 == 0xf2 && !(p[1] & 3));
            const uint32_t *to = (const uint32_t *)(uintptr_t)((uint64_t)p[2] << 32 | p[1]);
            game.calls++;
            dispatches += gpu_words(to, to + (p[3] & 0xfffff), 1);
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

static int gpu_run(void)
{
    return gpu_words(game.ring, game.cb.up, 0);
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
    for (int i = 0; i < 3; i++, pad(0), frame(16667))
        CHECK(pad(IG_PAD_DOWN) == 0);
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

static void case_missed(void)
{
    game_start();
    game_register();
    CHECK(frames(30) == 1 && outbox().state == IG_READY);
    game.register_in_flip = 1;
    frames(30);
    CHECK(outbox().state == IG_REFUSED && outbox().why == IG_WHY_LAYOUT);
    game_register();
    CHECK(frames(30) == 1 && outbox().state == IG_READY);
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

static void case_flexible(void)
{
    game_start();
    game.room = 16 << 20;
    game.flexible = 32 << 20;
    game_register();
    CHECK(frames(30) == 1 && outbox().state == IG_READY && !game.allocs && game.flexed);
}

static void case_late(void)
{
    game_start();
    CHECK(frames(320) == 0 && outbox().why == IG_WHY_LATE && !game.nops);
    CHECK(pad(IG_PAD_L3 | IG_PAD_R3) == (IG_PAD_L3 | IG_PAD_R3));
}

static uint8_t g_file[4096] __attribute__((aligned(16)));

static void add_shader(uint32_t at, uint32_t tag, const igs_binding *b, uint32_t count, uint32_t table)
{
    igs_header *s = (igs_header *)(void *)(g_file + at);
    *s = (igs_header){.magic = IGS_MAGIC, .header_bytes = (uint32_t)(sizeof(*s) + count * sizeof(*b) + 15) & ~15u, .code_bytes = 64, .wave_size = 32, .workgroup = {8, 8, 1},
                      .user_words = 1, .table_bytes = table, .address32_hi = IG_SHADER_WINDOW, .binding_count = count};
    memcpy(s + 1, b, count * sizeof(*b));
    uint32_t *code = (uint32_t *)(void *)(g_file + at + s->header_bytes);
    for (int i = 0; i < 16; i++)
        code[i] = tag;
}

static uint32_t make_pack(uint32_t w, uint32_t h)
{
    memset(g_file, 0, sizeof(g_file));
    igp_header *p = (igp_header *)(void *)g_file;
    *p = (igp_header){.magic = IGP_MAGIC, .header_bytes = sizeof(*p), .file_bytes = 2048, .frame_w = w, .frame_h = h, .states = 2, .image_count = 4, .images_at = 96,
                      .shader_count = 2, .shaders_at = 160, .list_count = 4, .lists_at = 192, .pass_count = 4, .passes_at = 256, .bind_count = 10, .binds_at = 320,
                      .block_bytes = 16, .block_at = 416, .phase_at = 4};
    igp_image images[4] = {{64, 64, IG_F_RGBA16F, IGP_WORK, 0}, {(uint16_t)w, (uint16_t)h, 0, IGP_NEWER, 0}, {(uint16_t)w, (uint16_t)h, 0, IGP_OLDER, 0}, {(uint16_t)w, (uint16_t)h, 0, IGP_ADDED, 0}};
    memcpy(g_file + p->images_at, images, sizeof(images));
    igp_shader shaders[2] = {{512, 144}, {768, 160}};
    memcpy(g_file + p->shaders_at, shaders, sizeof(shaders));
    igs_binding real[1] = {{1, IGS_STORAGE_IMAGE, 32, 0}};
    igs_binding added[4] = {{0, IGS_UNIFORM_BUFFER, 16, 0}, {1, IGS_SAMPLED_IMAGE, 48, 16}, {2, IGS_SAMPLED_IMAGE, 48, 64}, {3, IGS_STORAGE_IMAGE, 32, 112}};
    add_shader(512, CODE_REAL, real, 1, 32);
    add_shader(768, CODE_ADDED, added, 4, 144);
    igp_list lists[4] = {{IGP_REAL, 0, 0, 0, 1}, {IGP_ADDED_LIST, 0, 0, 1, 1}, {IGP_REAL, 1, 0, 2, 1}, {IGP_ADDED_LIST, 1, 0, 3, 1}};
    memcpy(g_file + p->lists_at, lists, sizeof(lists));
    igp_pass passes[4] = {{0, 8, 8, 1, 0}, {1, 160, 90, 4, 1}, {0, 8, 8, 1, 5}, {1, 160, 90, 4, 6}};
    memcpy(g_file + p->passes_at, passes, sizeof(passes));
    igp_bind binds[10] = {{1, IGP_WRITE, 0, 0, 0, 0}, {0, IGP_BLOCK, 0, 0, 0, 0}, {1, IGP_READ, 0, 0, 1, 0}, {2, IGP_READ, 0, 1, 2, 0}, {3, IGP_WRITE, 0, 0, 3, 0}};
    memcpy(binds + 5, binds, 5 * sizeof(binds[0]));
    memcpy(g_file + p->binds_at, binds, sizeof(binds));
    p->sum = igp_sum(g_file, p->file_bytes);
    return p->file_bytes;
}

static void test_pack(void)
{
    static ig_lsfg g;
    uint32_t bytes = make_pack(1280, 720);
    CHECK(ig_graph_check(g_file, bytes) == 0 && ig_graph_open(&g, g_file, bytes, 3) == 0);
    CHECK(g.images_bytes == 0x10000 && g.uses[IGP_OLDER] && !g.uses[IGP_SCRATCH]);
    CHECK(ig_graph_most_words(&g, 1) == 2 * (17 + 46 + 3 + 2));
    uint64_t window = (uint64_t)IG_SHADER_WINDOW << 32;
    CHECK(ig_graph_reach(&g, window) && !ig_graph_reach(&g, window + (1ull << 32)) && !ig_graph_reach(&g, window + 128) && !ig_graph_reach(&g, window + 0xffffff00u));
    CHECK(ig_graph_check(g_file, bytes - 1) != 0 && ig_graph_check(NULL, 0) != 0 && ig_graph_open(&g, g_file, bytes, 4) != 0);
    int refused = 0, tried = 0;
    for (uint32_t i = 0; i < bytes; i++) {
        make_pack(1280, 720);
        g_file[i] ^= 0x41;
        tried++;
        refused += ig_graph_check(g_file, bytes) != 0;
        ((igp_header *)(void *)g_file)->sum = igp_sum(g_file, bytes);
        if (ig_graph_check(g_file, bytes) == 0)
            CHECK(ig_graph_open(&g, g_file, bytes, 1) == 0 || g.fixed_bytes);
    }
    CHECK(refused == tried);
}

static void test_plan(void)
{
    static const struct {
        uint32_t hz, vrr, fps, target, room, added, hold;
    } rows[] = {
        {60, 0, 30, 0, 1, 1, 1},  {60, 0, 60, 0, 1, 0, 0},   {60, 0, 40, 0, 1, 0, 0},  {60, 0, 20, 60, 3, 2, 1},  {60, 0, 30, 120, 3, 1, 1}, {60, 0, 30, 90, 3, 1, 1},
        {120, 0, 30, 0, 1, 1, 2}, {120, 0, 60, 0, 1, 1, 1},  {120, 0, 40, 120, 3, 2, 1}, {120, 0, 40, 60, 3, 0, 0}, {120, 0, 30, 120, 3, 3, 1}, {120, 0, 30, 90, 3, 1, 2},
        {120, 0, 30, 120, 1, 1, 2}, {120, 1, 30, 90, 3, 2, 1}, {120, 1, 45, 90, 3, 1, 1}, {120, 1, 30, 120, 3, 3, 1}, {120, 1, 100, 120, 3, 0, 0}, {120, 1, 48, 0, 1, 1, 1},
        {0, 0, 30, 0, 1, 0, 0},   {60, 0, 30, 0, 0, 0, 0},   {120, 0, 120, 0, 3, 0, 0}, {120, 0, 20, 0, 1, 1, 3},  {120, 0, 15, 0, 1, 0, 0},
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        ig_plan p = ig_plan_for((ig_display){rows[i].hz, rows[i].vrr}, 1000000 / rows[i].fps, rows[i].target, rows[i].room);
        if (p.added != rows[i].added || p.hold != rows[i].hold)
            fprintf(stderr, "row %zu: %u added, hold %u\n", i, p.added, p.hold);
        CHECK(p.added == rows[i].added && p.hold == rows[i].hold);
        CHECK(!rows[i].vrr || !p.added || p.gap_us == 1000000 / rows[i].fps / (p.added + 1));
    }
    for (uint32_t hz = 60; hz <= 120; hz += 60)
        for (uint32_t us = 5000; us < 200000; us += 37)
            for (uint32_t t = 0; t <= 120; t += 30) {
                ig_plan p = ig_plan_for((ig_display){hz, 0}, us, t, 3);
                CHECK(p.added <= 3 && (!p.added || ((p.added + 1) * p.hold * 1000000ull / hz <= us * 104ull / 100 && p.hold <= 3)));
            }
}

static void test_governor(void)
{
    ig_governor g = {0};
    ig_display tv60 = {60, 0};
    uint64_t now = 1000000;
    ig_plan p = {0, 0, 0};
    uint32_t seed = 7, on = 0;
#define RUN(count, us, jitter)                                                     \
    for (int i_ = 0; i_ < (count); i_++) {                                         \
        seed = seed * 1103515245u + 12345u;                                        \
        uint32_t d_ = (us) + ((jitter) ? (seed >> 16) % (2 * (jitter)) - (jitter) : 0); \
        now += d_;                                                                 \
        p = ig_governor_step(&g, now, d_, tv60, 0, 1);                             \
        on += p.added;                                                             \
    }
    RUN(31, 33333, 0);
    CHECK(!on);
    RUN(1, 33333, 0);
    CHECK(p.added == 1 && p.hold == 1);
    RUN(200, 33333, 5000);
    CHECK(p.added == 1);
    RUN(1, 120000, 0);
    CHECK(p.added == 1);
    for (int k = 0; k < 6; k++) {
        on = 0;
        RUN(2, 66667, 0);
        RUN(22, 33333, 500);
        CHECK(on == 24);
    }
    RUN(60, 16667, 0);
    CHECK(p.added == 0);
    RUN(100, 33333, 0);
    CHECK(p.added == 1);
    on = 0;
    RUN(400, 33333, 0);
    CHECK(on < 400 && on > 350);
    ig_governor_reset(&g);
    on = 0;
    RUN(400, 25000, 12000);
    CHECK(!on);
    g = (ig_governor){0};
    on = 0;
    RUN(2000, 33333, 500);
    CHECK(on > 1900 && on < 1969);
    g = (ig_governor){.own_us = 33333};
    on = 0;
    RUN(2000, 33333, 500);
    CHECK(on == 1969);
    ig_vblanks v = {0};
    for (uint64_t t = 0; t < 5; t++)
        ig_vblanks_add(&v, 1000000 + t * 1000000, t * 120, t * 60, 13);
    CHECK(v.seen.hz == 120 && !v.seen.vrr);
    ig_vblanks_reset(&v);
    for (uint64_t t = 0; t < 5; t++)
        ig_vblanks_add(&v, 1000000 + t * 1000000, t * 48, t * 30, 13);
    CHECK(v.seen.hz == 120 && v.seen.vrr);
    for (uint64_t t = 5; t < 20; t++)
        ig_vblanks_add(&v, 1000000 + t * 1000000, 192 + (t - 4) * 116, 120 + (t - 4) * 116, 13);
    CHECK(v.seen.hz == 120 && v.seen.vrr);
    for (uint64_t t = 20; t < 24; t++)
        ig_vblanks_add(&v, 1000000 + t * 1000000, 1932 + (t - 19) * 120, 1860 + (t - 19) * 60, 13);
    CHECK(v.seen.hz == 120 && !v.seen.vrr);
    ig_vblanks_reset(&v);
    for (uint64_t t = 0; t < 5; t++)
        ig_vblanks_add(&v, 1000000 + t * 1000000, t * 48, t * 30, 3);
    CHECK(!v.seen.hz);
}

typedef struct {
    uint32_t on;
    uint32_t switches;
    uint32_t late_switches;
    uint32_t frames;
    uint32_t slow;
    double fps;
} load_result;

static load_result under_load(double game_us, double added_us, double heavy_us, uint32_t heavy_every_s)
{
    ig_governor g = {.own_us = 33333};
    ig_display tv60 = {60, 0};
    ig_plan p = {0, 0, 0};
    load_result r = {0};
    double done = 0, shown = 0;
    uint32_t last = 0;
    while (shown < 180e6) {
        int heavy = heavy_every_s && (uint32_t)(shown / 1e6) % (2 * heavy_every_s) >= heavy_every_s;
        double begin = done > shown - 33333 ? done : shown - 33333;
        done = begin + game_us + (heavy ? heavy_us : 0) + (p.added ? added_us : 0);
        double at = (double)(uint64_t)(done / 16667.0 + 0.9999) * 16667.0;
        at = at < shown + 33333 ? shown + 33334 : at;
        p = ig_governor_step(&g, (uint64_t)at, (uint32_t)(at - shown), tv60, 0, 1);
        shown = at;
        if (p.added != last) {
            r.switches++;
            r.late_switches += shown > 60e6;
        }
        last = p.added;
        if (shown > 60e6) {
            r.frames++;
            r.on += p.added;
        }
    }
    r.slow = g.slow;
    r.fps = r.frames / 120.0;
    return r;
}

static void test_load(void)
{
    load_result r = under_load(28000, 3000, 0, 0);
    CHECK(r.switches == 1 && !r.slow && r.on == r.frames && r.fps > 29.9);
    static const double fine[][2] = {{30000, 4000}, {30000, 5000}, {31000, 3500}, {31000, 5000}, {32000, 2500}, {32000, 5000}};
    for (size_t i = 0; i < sizeof(fine) / sizeof(fine[0]); i++) {
        r = under_load(fine[i][0], fine[i][1], 0, 0);
        CHECK(!r.slow && r.on == r.frames && !r.late_switches && r.fps > 26.0);
    }
    static const double tight[][2] = {{32000, 9000}, {30000, 12000}, {29000, 20000}};
    for (size_t i = 0; i < sizeof(tight) / sizeof(tight[0]); i++) {
        r = under_load(tight[i][0], tight[i][1], 0, 0);
        CHECK(r.slow && r.on * 20 < r.frames && r.switches <= 8 && r.fps > 29.0);
    }
    r = under_load(30000, 1000, 6000, 10);
    CHECK(!r.slow && r.switches < 40);
    ig_governor g = {.slow = 1, .strikes = 3};
    ig_governor_reset(&g);
    CHECK(g.slow);
    ig_governor_forgive(&g);
    CHECK(!g.slow && !g.strikes);
    g = (ig_governor){.slow = 1, .strikes = 3, .slow_until = 100000000, .own_us = 33333};
    uint64_t now = 1000000;
    ig_plan p = {0, 0, 0};
    while (now < 99000000) {
        now += 33333;
        p = ig_governor_step(&g, now, 33333, (ig_display){60, 0}, 0, 1);
        CHECK(!p.added && g.slow);
    }
    for (int i = 0; i < 100; i++) {
        now += 33333;
        p = ig_governor_step(&g, now, 33333, (ig_display){60, 0}, 0, 1);
    }
    CHECK(p.added == 1 && !g.slow && g.strikes == 2);
}

static struct {
    uint32_t marker;
    int32_t rc;
    uint32_t pending;
    uint32_t made[64];
    uint64_t at[64];
    int count;
    uint64_t now;
} pf;

static uint32_t pf_marker(void *ctx)
{
    (void)ctx;
    return pf.marker;
}

static int32_t pf_flip(void *ctx, const ig_job *job, uint32_t index)
{
    (void)ctx;
    (void)job;
    if (!pf.rc) {
        pf.at[pf.count % 64] = pf.now;
        pf.made[pf.count++ % 64] = index;
    }
    return pf.rc;
}

static uint32_t pf_pending(void *ctx, const ig_job *job)
{
    (void)ctx;
    (void)job;
    return pf.pending;
}

static const ig_pacer_ops g_pf = {NULL, pf_marker, pf_flip, pf_pending};

static void pf_run(ig_pacer *p, uint64_t us)
{
    for (uint64_t end = pf.now + us; pf.now < end; pf.now += 50)
        ig_pacer_step(p, pf.now, &g_pf);
}

static void test_pacer(void)
{
    ig_pacer p = {0};
    ig_job j = {.count = 2, .index = {4, 0}, .gap_us = 11111};
    pf.now = 1000000;
    for (uint32_t i = 1; i <= 10; i++) {
        j.mark = i;
        CHECK(ig_pacer_give(&p, &j));
        pf_run(&p, 5000);
        CHECK(pf.count == (int)(i - 1) * 2);
        pf.marker = i;
        uint64_t t0 = pf.now;
        pf_run(&p, 28333);
        CHECK(pf.count == (int)i * 2 && pf.made[pf.count - 2] == 4 && pf.made[pf.count - 1] == 0);
        CHECK(pf.at[pf.count - 2] - t0 >= 11111 && pf.at[pf.count - 2] - t0 < 11300 && pf.at[pf.count - 1] - t0 >= 22222 && pf.at[pf.count - 1] - t0 < 22400);
    }
    int count = pf.count;
    j.mark = 11;
    ig_pacer_give(&p, &j);
    j.mark = 12;
    ig_pacer_give(&p, &j);
    pf.marker = 12;
    pf_run(&p, 1000);
    CHECK(pf.count == count && p.taken == 11 && p.dropped == 2);
    ig_pacer_forget(&p);
    pf_run(&p, 60000);
    CHECK(pf.count == count && p.taken == 12);
    j.mark = 13;
    ig_pacer_give(&p, &j);
    pf_run(&p, 400000);
    CHECK(pf.count == count && p.taken == 13);
    for (uint32_t i = 0; i < 8; i++)
        CHECK(ig_pacer_give(&p, &j) == (i < 7));
    ig_pacer_forget(&p);
    pf_run(&p, 5000);
    pf.rc = (int32_t)0x80290001;
    for (uint32_t i = 20; i < 24; i++) {
        j.mark = pf.marker = i;
        CHECK(ig_pacer_give(&p, &j));
        pf_run(&p, 33333);
    }
    CHECK(p.failed && !ig_pacer_give(&p, &j));
    p = (ig_pacer){0};
    pf.rc = 0;
    pf.pending = 1;
    for (uint32_t i = 30; i < 45; i++) {
        j.mark = pf.marker = i;
        ig_pacer_give(&p, &j);
        pf_run(&p, 33333);
    }
    CHECK(p.failed);
}

static void fg_start(uint32_t hz, uint32_t code, uint32_t target, uint32_t stage)
{
    game_start();
    tv.hz = hz;
    tv.code = code;
    tv.screen = 99;
    static ig_lsfg graph;
    uint32_t bytes = make_pack(SCREEN_W, SCREEN_H);
    CHECK(ig_graph_open(&graph, g_file, bytes, IG_ADDED_MAX) == 0);
    g_inbox.calls = (ig_fg_calls){
        .unmap = (uint64_t)(uintptr_t)fake_unmap,
        .vblank_status = (uint64_t)(uintptr_t)fake_vblank_status,
        .resolution_status = (uint64_t)(uintptr_t)fake_resolution_status,
        .submit_flip = (uint64_t)(uintptr_t)fake_submit,
        .thread_create = (uint64_t)(uintptr_t)fake_thread,
        .sleep_us = (uint64_t)(uintptr_t)fake_sleep,
    };
    g_inbox.offers[0] = (ig_offer){SCREEN_W, SCREEN_H, (uint32_t)graph.images_bytes, (uint32_t)graph.fixed_bytes};
    g_inbox.stage = stage;
    ig_settings s;
    ig_settings_defaults(&s);
    s.fg = 1;
    s.fg_target = target;
    inbox(1, 2, &s);
}

static struct {
    uint32_t index;
    uint32_t buffers;
    uint32_t tone;
    uint32_t pack_bytes;
    uint32_t revision;
    int last;
} play;

static void daemon_turn(void)
{
    const ig_outbox *o = &ig_block.outbox;
    if (!ig_outbox_ok(o) || !(o->fg_flags & IG_FG_ASKING) || o->pack_token == g_inbox.pack_token)
        return;
    g_inbox.pack_token = o->pack_token;
    g_inbox.pack_bytes = play.pack_bytes;
    if (play.pack_bytes)
        memcpy((void *)(uintptr_t)o->pack_at, g_file, play.pack_bytes);
}

static void play_frame(uint32_t us)
{
    static uint64_t beat;
    uint32_t buffers = play.buffers ? play.buffers : 3;
    ig_settings s = ig_block.inbox.settings;
    tv_run(g_clock + us);
    play.index = (play.index + 1) % buffers;
    for (int i = 0; i < 100 && tv_uses(play.index); i++)
        tv_run(g_clock + 1000);
    CHECK(!tv_uses(play.index));
    play.tone = (play.tone + 8) & 0x7f;
    memset(game.screen[play.index], (int)play.tone, (size_t)ig_tiled_bytes(SCREEN_W, SCREEN_H));
    game.cb = (ig_command_buffer){.bottom = game.ring, .top = game.ring + RING_WORDS, .up = game.ring, .down = game.ring + (game.room_words ? game.room_words : RING_WORDS)};
    game.logged = 0;
    if (g_clock > beat + 1000000) {
        beat = g_clock;
        inbox(1, 2, &s);
    }
    daemon_turn();
    CHECK(ig_hook_flip((uint64_t)(uintptr_t)&game.cb, 3, play.index, 1, 5, 0) != 99);
    play.last = gpu_run();
    for (int i = 0; i < game.logged; i++)
        tv_push(game.log[i]);
}

static void play_frames(int n, uint32_t us)
{
    for (int i = 0; i < n; i++)
        play_frame(us);
}

static void even(uint32_t frames, uint64_t want)
{
    int good = 0;
    for (uint32_t i = 0; i < frames; i++) {
        uint64_t n = tv.count - 2 - i, gap = tv.shown_at[n % 4096] - tv.shown_at[(n - 1) % 4096];
        good += gap + 1200 > want && gap < want + 1200;
    }
    if (good != (int)frames)
        fprintf(stderr, "%d of %u gaps are near %u us\n", good, frames, (unsigned)want);
    CHECK(good == (int)frames);
}

static uint32_t tone_of(uint32_t index)
{
    return *(uint32_t *)(void *)((uint8_t *)(uintptr_t)game.shown[index] + ig_tiled_offset(SCREEN_W, 640, 100)) & 255;
}

static void case_double(void)
{
    fg_start(60, 3, IG_TARGET_DOUBLE, 0);
    play.pack_bytes = 2048;
    CHECK(game_register() == 0 && game.registered == 6 && game.allocs == 2);
    CHECK(game.shown[3] == (uint64_t)(uintptr_t)game.direct[1] + 0x10000 + ig_tiled_bytes(SCREEN_W, SCREEN_H));
    play_frames(20, 33333);
    CHECK(ig_block.outbox.fg_state == IG_FG_WAITING && game.logged == 1 && !game.added_writes);
    play_frames(80, 33333);
    CHECK(ig_block.outbox.fg_state == IG_FG_ON && ig_block.outbox.fg_times == 2 && tv.rate == 0 && game.logged == 2);
    CHECK(game.log[0] >= 3 && game.log[1] == play.index && game.phase[0] == 0.5f);
    CHECK(tone_of(game.log[1]) == play.tone && (play.tone < 8 || tone_of(game.log[0]) == play.tone - 4));
    CHECK(play.last == 5 && game.calls > 20);
    even(40, 16667);
    play_frames(40, 33333);
    CHECK(ig_block.outbox.shown_x10 > 570 && ig_block.outbox.shown_x10 < 630 && ig_block.outbox.fps_x10 > 290 && ig_block.outbox.fps_x10 < 310);
    uint32_t hud = *(uint32_t *)(void *)((uint8_t *)(uintptr_t)game.shown[game.log[0]] + ig_tiled_offset(SCREEN_W, 1200, 719));
    CHECK((hud & 0xffffff) != 0x010101u * tone_of(game.log[0]));
    ig_settings s = ig_block.outbox.settings;
    s.fg = 0;
    int sets = tv.rate_sets;
    inbox(1, 3, &s);
    play_frame(33333);
    CHECK(game.logged == 1 && game.log[0] == play.index && tv.rate == 0 && tv.rate_sets == sets);
    play_frames(30, 33333);
    CHECK(game.logged == 1 && ig_block.outbox.fg_state == IG_FG_OFF);
    s.fg = 1;
    inbox(1, 4, &s);
    play_frames(60, 33333);
    CHECK(game.logged == 2 && game.allocs == 3);
}

static void case_limit(void)
{
    fg_start(60, 3, IG_TARGET_DOUBLE, 0);
    play.pack_bytes = 2048;
    CHECK(ig_hook_flip_rate(3, 1) == 0 && tv.rate == 1);
    CHECK(game_register() == 0);
    play_frames(100, 33333);
    CHECK(ig_block.outbox.fg_state == IG_FG_ON && tv.rate == 0);
    for (int i = 0; i < 80; i++) {
        CHECK(ig_hook_flip_rate(3, 1) == 0 && tv.rate == 0);
        play_frame(33333);
        CHECK(game.logged == 2);
    }
    CHECK(ig_block.outbox.fg_times == 2 && ig_block.outbox.shown_x10 > 570 && ig_block.outbox.shown_x10 < 630);
    ig_hook_flip_rate(3, 2);
    CHECK(tv.rate == 0);
    ig_settings s = ig_block.outbox.settings;
    s.fg = 0;
    inbox(1, 3, &s);
    play_frame(33333);
    CHECK(game.logged == 1 && tv.rate == 2);
    CHECK(ig_hook_flip_rate(3, 1) == 0 && tv.rate == 1);
}

static int frames_until_free(int most)
{
    for (int i = 0; i < most; i++) {
        play_frame(16667);
        if (ig_block.outbox.fps_x10 > 590 && game.logged == 1)
            return i;
    }
    return most;
}

static void case_faster(void)
{
    fg_start(60, 3, IG_TARGET_DOUBLE, 0);
    play.pack_bytes = 2048;
    game_register();
    play_frames(100, 33333);
    CHECK(game.logged == 2);
    play_frames(60, 16667);
    CHECK(game.logged == 2 && ig_block.outbox.fps_x10 < 310);
    CHECK(frames_until_free(900) < 900 && tv.rate == 0);
    play_frames(300, 16667);
    CHECK(game.logged == 1 && ig_block.outbox.fps_x10 > 590);
}

static void case_faster_asked(void)
{
    fg_start(60, 3, IG_TARGET_DOUBLE, 0);
    play.pack_bytes = 2048;
    ig_hook_flip_rate(3, 1);
    game_register();
    play_frames(100, 33333);
    CHECK(game.logged == 2 && tv.rate == 0);
    ig_hook_flip_rate(3, 0);
    CHECK(frames_until_free(80) < 80 && tv.rate == 0);
    ig_hook_flip_rate(3, 1);
    play_frames(80, 33333);
    for (int i = 0; i < 1200; i++) {
        play_frame(33333);
        CHECK(game.logged == 2);
    }
}

static void case_queue(void)
{
    uint64_t v[16], shown = 0;
    fg_start(60, 3, IG_TARGET_DOUBLE, 0);
    play.pack_bytes = 2048;
    CHECK(game_register() == 0);
    CHECK(ig_hook_flip_status(3, v) == 0 && v[0] == tv.count && ig_hook_flip_pending(4) == -1);
    play_frames(100, 33333);
    CHECK(ig_block.outbox.fg_state == IG_FG_ON && ig_hook_flip_status(3, v) == 0);
    shown = v[0];
    uint64_t from = shown, real_from = tv.count;
    for (int i = 0; i < 80; i++) {
        play_frame(27333);
        CHECK(game.logged == 2);
        for (int step = 0; step < 6; step++) {
            uint32_t real = tv.tail - tv.head;
            CHECK(ig_hook_flip_pending(3) == (int32_t)(real / 2));
            CHECK(ig_hook_flip_status(3, v) == 0 && v[6] >> 32 == real / 2 && (uint32_t)v[6] == real / 2 && (uint32_t)v[7] < 3);
            CHECK(v[0] >= shown && v[0] <= shown + 1);
            shown = v[0];
            tv_run(g_clock + 1000);
        }
    }
    CHECK(shown - from >= 79 && shown - from <= 81 && tv.count - real_from >= 158);
}

static void case_rates(void)
{
    fg_start(120, 13, IG_TARGET_120, 0);
    play.pack_bytes = 2048;
    game_register();
    CHECK(game.registered == 12);
    play_frames(200, 16667);
    CHECK(game.logged == 2);
    play_frames(100, 25000);
    CHECK(game.logged == 3 && tv.rate == 0);
    even(60, 8333);
    play_frames(120, 33333);
    CHECK(game.logged == 4);
    even(60, 8333);
    play_frames(700, 16667);
    CHECK(game.logged == 2);
    even(60, 8333);
    play_frames(60, 8333);
    play_frames(200, 8333);
    CHECK(tv.count > 200);
    for (int i = 0; i < 60; i++)
        play_frame(i % 2 ? 9000 : 70000);
    CHECK(game.logged == 1);
}

static void case_target_60(void)
{
    fg_start(60, 3, IG_TARGET_60, 0);
    play.pack_bytes = 2048;
    CHECK(game_register() == 0 && game.registered == 9);
    play_frames(100, 50000);
    CHECK(game.logged == 3 && ig_block.outbox.fg_times == 3 && ig_block.outbox.fg_state == IG_FG_ON);
    even(60, 16667);
    play_frames(100, 33333);
    CHECK(game.logged == 2);
    even(60, 16667);
}

static void case_vrr(void)
{
    fg_start(48, 13, IG_TARGET_90, 0);
    play.pack_bytes = 2048;
    game_register();
    play_frames(120, 33333);
    CHECK(ig_block.outbox.vrr && ig_block.outbox.display_hz == 120 && tv.threads == 1);
    CHECK(game.logged == 1 && game.log[0] >= 3 && tv.submits > 60);
    even(60, 11111);
    tv.submit_rc = -1;
    play_frames(40, 33333);
    CHECK(ig_block.outbox.fg_state == IG_FG_REFUSED && ig_block.outbox.fg_why == IG_FG_FLIPS && game.logged == 1 && game.log[0] == play.index);
}

static void case_vrr_count(void)
{
    uint64_t v[16];
    fg_start(48, 13, IG_TARGET_90, 0);
    play.pack_bytes = 2048;
    game_register();
    CHECK(ig_hook_flip_status(3, v) == 0 && v[0] == 0);
    int played = 0;
    ig_settings s = ig_block.inbox.settings;
    for (int round = 0; round < 6; round++) {
        for (int i = 0; i < 150; i++, played++) {
            play_frame(i % 10 == 9 && round % 2 ? 12000 : 33333);
            CHECK(ig_hook_flip_status(3, v) == 0 && v[0] <= (uint64_t)played + 1 && v[0] + 3 > (uint64_t)played);
        }
        CHECK(round || (ig_block.outbox.fg_times == 3 && tv.submits > 60));
        if (round == 2)
            tv.submit_rc = -1;
        s.fg = round % 2;
        inbox(1, 10 + (uint32_t)round, &s);
    }
    tv_run(g_clock + 200000);
    CHECK(ig_hook_flip_status(3, v) == 0 && v[0] == (uint64_t)played && ig_hook_flip_pending(3) == 0);
}

static void case_vrr_full(void)
{
    fg_start(48, 13, IG_TARGET_120, 0);
    play.pack_bytes = 2048;
    game_register();
    play_frames(200, 34483);
    CHECK(ig_block.outbox.fg_state == IG_FG_ON && ig_block.outbox.fg_times == 4 && ig_block.outbox.vrr);
    for (int i = 0; i < 600; i++) {
        play_frame(34483);
        CHECK(ig_block.outbox.fg_state == IG_FG_ON && ig_block.outbox.fg_times == 4 && ig_block.outbox.vrr);
    }
    even(120, 8621);
}

static void case_two_buffers(void)
{
    fg_start(60, 3, IG_TARGET_DOUBLE, 0);
    play.pack_bytes = 2048;
    play.buffers = 2;
    CHECK(ig_hook_register(3, 0, 0, (uint64_t)(uintptr_t)game.buf, 2, (uint64_t)(uintptr_t)&game.attr, 7, 8) == 0 && game.registered == 4);
    play_frames(120, 33333);
    CHECK(game.logged == 2 && ig_block.outbox.fg_state == IG_FG_ON);
    even(40, 16667);
}

static void case_fg_refused(void)
{
    fg_start(60, 3, IG_TARGET_DOUBLE, 0);
    game.refuse_more = 1;
    CHECK(game_register() == 0 && game.registered == 3);
    play_frames(60, 33333);
    CHECK(ig_block.outbox.fg_why == IG_FG_BUFFERS && game.logged == 1 && play.last == 1 && !tv.rate_sets);
}

static void case_fg_memory(void)
{
    fg_start(60, 3, IG_TARGET_120, 0);
    game.room = 70 << 20;
    CHECK(game_register() == 0 && game.registered == 3 && !game.allocs);
    play_frames(60, 33333);
    CHECK(ig_block.outbox.fg_why == IG_FG_MEMORY && game.logged == 1 && ig_block.outbox.state == IG_READY);
}

static void case_fg_less(void)
{
    fg_start(120, 13, IG_TARGET_120, 0);
    play.pack_bytes = 2048;
    game.room = (88ull << 20) + (20ull << 20);
    CHECK(game_register() == 0 && game.registered == 6);
    game.room = 88ull << 20;
    play_frames(80, 33333);
    CHECK(game.logged == 2 && ig_block.outbox.state == IG_READY);
}

static void case_fg_no_pack(void)
{
    fg_start(60, 3, IG_TARGET_DOUBLE, 0);
    CHECK(game_register() == 0 && game.registered == 6);
    play_frames(60, 33333);
    CHECK(ig_block.outbox.fg_why == IG_FG_NO_PACK && game.logged == 1);
    play.pack_bytes = 2048;
    play_frames(400, 33333);
    CHECK(game.logged == 2);
}

static void case_fg_no_offer(void)
{
    fg_start(60, 3, IG_TARGET_DOUBLE, 0);
    g_inbox.offers[0].width = 1920;
    ig_settings s = ig_block.inbox.settings;
    inbox(1, 2, &s);
    CHECK(game_register() == 0 && game.registered == 3 && !game.allocs);
    play_frames(30, 33333);
    CHECK(ig_block.outbox.fg_why == IG_FG_NO_PACK);
}

static uint64_t register_as(uint32_t width, uint32_t height)
{
    static uint8_t *other[3];
    ig_video_buffer buf[3] = {game.buf[0], game.buf[1], game.buf[2]};
    ig_video_attribute attr = game.attr;
    attr.width = width;
    attr.height = height;
    for (int i = 0; i < 3 && width != SCREEN_W; i++) {
        other[i] = other[i] ? other[i] : aligned_alloc(0x10000, (size_t)ig_tiled_bytes(width, height));
        buf[i].data = (uint64_t)(uintptr_t)other[i];
    }
    return ig_hook_register(3, 0, 0, (uint64_t)(uintptr_t)buf, 3, (uint64_t)(uintptr_t)&attr, 7, 8);
}

static void case_fg_grows(void)
{
    fg_start(60, 3, IG_TARGET_DOUBLE, 0);
    play.pack_bytes = 2048;
    CHECK(register_as(1920, 1080) == 0 && game.registered == 3 && !game.allocs);
    CHECK(register_as(SCREEN_W, SCREEN_H) == 0 && game.registered == 6);
    play_frames(100, 33333);
    CHECK(game.logged == 2 && ig_block.outbox.fg_state == IG_FG_ON);
    even(40, 16667);
}

static void case_fg_sizes(void)
{
    fg_start(60, 3, IG_TARGET_DOUBLE, 0);
    play.pack_bytes = 2048;
    ig_settings s = ig_block.inbox.settings;
    g_inbox.offers[1] = g_inbox.offers[0];
    g_inbox.offers[1].width = 1920;
    g_inbox.offers[1].height = 1080;
    inbox(1, 2, &s);
    CHECK(register_as(1920, 1080) == 0 && game.registered == 6 && game.allocs == 2);
    CHECK(register_as(SCREEN_W, SCREEN_H) == 0 && game.registered == 6 && game.allocs == 4 && game.releases == 2);
    play_frames(100, 33333);
    CHECK(game.logged == 2 && ig_block.outbox.fg_mb < 64);
    CHECK(register_as(1920, 1080) == 0 && game.registered == 6 && game.releases == 2);
    CHECK(register_as(SCREEN_W, SCREEN_H) == 0 && game.registered == 6 && game.releases == 4);
    play_frames(10, 33333);
    CHECK(game.releases == 4 && game.logged == 1);
    play_frames(100, 33333);
    CHECK(game.releases == 6 && game.logged == 2 && ig_block.outbox.fg_state == IG_FG_ON);
    game.refuse_more = 1;
    CHECK(register_as(SCREEN_W, SCREEN_H) == 0 && game.registered == 3);
    play_frames(30, 33333);
    CHECK(game.releases == 8 && game.logged == 1 && ig_block.outbox.fg_why == IG_FG_BUFFERS && !ig_block.outbox.fg_mb);
}

static void case_fg_bad_pack(void)
{
    fg_start(60, 3, IG_TARGET_DOUBLE, 0);
    game_register();
    play.pack_bytes = 2048;
    g_file[700] ^= 1;
    play_frames(60, 33333);
    CHECK(ig_block.outbox.fg_why == IG_FG_BAD_PACK && game.logged == 1 && ig_block.outbox.state == IG_READY);
}

static void case_fg_late(void)
{
    fg_start(60, 3, IG_TARGET_DOUBLE, 0);
    ig_settings s = ig_block.inbox.settings;
    s.fg = 0;
    inbox(1, 2, &s);
    CHECK(game_register() == 0 && game.registered == 3);
    s.fg = 1;
    inbox(1, 3, &s);
    play_frames(40, 33333);
    CHECK(ig_block.outbox.fg_why == IG_FG_NEXT_START && game.logged == 1);
}

static void case_fg_functions(void)
{
    fg_start(60, 3, IG_TARGET_DOUBLE, 0);
    g_inbox.calls.vblank_status = 0;
    ig_settings s = ig_block.inbox.settings;
    inbox(1, 2, &s);
    CHECK(game_register() == 0 && game.registered == 3);
    play_frames(40, 33333);
    CHECK(ig_block.outbox.fg_why == IG_FG_FUNCTIONS && play.last == 1);
}

static void case_fg_breaks(void)
{
    fg_start(60, 3, IG_TARGET_DOUBLE, 0);
    play.pack_bytes = 2048;
    game_register();
    play_frames(100, 33333);
    CHECK(game.logged == 2);
    play_frame(30000000);
    CHECK(game.logged == 1 && game.log[0] == play.index && tv.rate == 0);
    play_frames(200, 33333);
    CHECK(game.logged == 2);
    game.room_words = 300;
    play_frame(33333);
    CHECK(game.logged == 1 && play.last == 0);
    game.room_words = 0;
    play_frame(33333);
    CHECK(game.logged == 1 && play.last > 0);
    play_frame(33333);
    CHECK(game.logged == 2);
    ig_settings s = ig_block.outbox.settings;
    inbox(0, 2, &s);
    play_frame(33333);
    CHECK(game.logged == 1 && play.last == 0 && tv.rate == 0);
    inbox(1, 2, &s);
    play_frames(80, 33333);
    CHECK(game.logged == 2);
    game.attr.width = 1920;
    game.attr.height = 1080;
    CHECK(game_register() == 0 && game.registered == 3);
    play_frame(33333);
    CHECK(game.logged == 1 && ig_block.outbox.fg_state != IG_FG_ON);
}

static void case_fg_room(void)
{
    fg_start(60, 3, IG_TARGET_DOUBLE, 0);
    play.pack_bytes = 2048;
    game_register();
    play_frames(100, 33333);
    CHECK(game.logged == 2);
    game.room_words = 450;
    for (int i = 0; i < 200; i++) {
        play_frame(33333);
        CHECK(play.last >= 1 && game.logged == 1);
    }
    CHECK(ig_block.outbox.state == IG_READY && ig_block.outbox.fg_state == IG_FG_REFUSED && ig_block.outbox.fg_why == IG_FG_COMMANDS);
    uint32_t lost = ig_block.outbox.fg_lost;
    game.room_words = 0;
    play_frames(100, 33333);
    CHECK(play.last == 1 && ig_block.outbox.fg_lost == lost && ig_block.outbox.fg_why == IG_FG_COMMANDS);
    ig_settings s = ig_block.outbox.settings;
    s.fg = 0;
    inbox(1, 3, &s);
    play_frames(5, 33333);
    s.fg = 1;
    inbox(1, 4, &s);
    play_frames(80, 33333);
    CHECK(game.logged == 2 && ig_block.outbox.fg_state == IG_FG_ON);
}

static void case_fg_room_bare(void)
{
    fg_start(60, 3, IG_TARGET_DOUBLE, 0);
    play.pack_bytes = 2048;
    game_register();
    play_frames(100, 33333);
    CHECK(game.logged == 2);
    ig_settings s = ig_block.outbox.settings;
    s.hud = 0;
    inbox(1, 3, &s);
    play_frames(5, 33333);
    CHECK(game.logged == 2);
    game.room_words = 20;
    play_frames(200, 33333);
    CHECK(game.logged == 1 && ig_block.outbox.state == IG_READY && tv.rate == 0);
    CHECK(ig_block.outbox.fg_state == IG_FG_REFUSED && ig_block.outbox.fg_why == IG_FG_COMMANDS);
}

static void case_fg_slow(void)
{
    fg_start(60, 3, IG_TARGET_DOUBLE, 0);
    play.pack_bytes = 2048;
    game_register();
    play_frames(100, 33333);
    CHECK(game.logged == 2);
    for (int i = 0; i < 900; i++)
        play_frame(game.logged == 2 && i % 2 ? 50000 : 33333);
    CHECK(game.logged == 1 && ig_block.outbox.fg_state == IG_FG_REFUSED && ig_block.outbox.fg_why == IG_FG_SLOW && ig_block.outbox.state == IG_READY);
    play_frame(3000000);
    play_frames(400, 33333);
    CHECK(game.logged == 1 && ig_block.outbox.fg_why == IG_FG_SLOW);
    ig_settings s = ig_block.outbox.settings;
    s.fg_model = IG_MODEL_4;
    inbox(1, 3, &s);
    play_frames(100, 33333);
    CHECK(game.logged == 2 && ig_block.outbox.fg_state == IG_FG_ON);
}

static void case_fg_fewer(void)
{
    fg_start(120, 13, IG_TARGET_120, 0);
    play.pack_bytes = 2048;
    game_register();
    play_frames(100, 33333);
    CHECK(game.logged == 4);
    game.room_words = 700;
    play_frames(200, 33333);
    uint32_t lost = ig_block.outbox.fg_lost;
    play_frames(60, 33333);
    CHECK(game.logged == 2 && play.last > 1 && ig_block.outbox.state == IG_READY && ig_block.outbox.fg_state == IG_FG_ON && ig_block.outbox.fg_lost == lost);
    even(40, 16667);
}

static void case_fg_stall(void)
{
    fg_start(60, 3, IG_TARGET_DOUBLE, 0);
    play.pack_bytes = 2048;
    game_register();
    play_frames(100, 33333);
    CHECK(game.logged == 2);
    game.stall = 1;
    play_frames(10, 33333);
    CHECK(game.logged == 1 && play.last <= 1);
    play_frames(200, 33333);
    CHECK(game.logged == 1 && ig_block.outbox.why == IG_WHY_GPU && play.last == 0 && tv.rate == 0);
}

static void case_fg_stages(uint32_t stage)
{
    fg_start(60, 3, IG_TARGET_DOUBLE, stage);
    play.pack_bytes = 2048;
    CHECK(game_register() == 0 && game.registered == 6);
    play_frames(60, 33333);
    CHECK(!tv.rate_sets && game.logged == 1 && ig_block.outbox.state == IG_READY);
    CHECK((game.calls > 0) == (stage != IG_FG_STAGE_BUFFERS));
    CHECK((game.added_writes > 0) == (stage == IG_FG_STAGE_GENERATE));
    CHECK((game.log[0] >= 3) == (stage == IG_FG_STAGE_COPY));
    if (stage == IG_FG_STAGE_COPY)
        CHECK(tone_of(game.log[0]) == play.tone);
}

static void case_stage_buffers(void)
{
    case_fg_stages(IG_FG_STAGE_BUFFERS);
}

static void case_stage_jump(void)
{
    case_fg_stages(IG_FG_STAGE_JUMP);
}

static void case_stage_copy(void)
{
    case_fg_stages(IG_FG_STAGE_COPY);
}

static void case_stage_generate(void)
{
    case_fg_stages(IG_FG_STAGE_GENERATE);
}

static void case_stage_off(void)
{
    fg_start(60, 3, IG_TARGET_DOUBLE, IG_FG_STAGE_OFF);
    CHECK(game_register() == 0 && game.registered == 3 && !game.allocs);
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
    test_pack();
    test_plan();
    test_governor();
    test_load();
    test_pacer();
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
    in_child(case_missed);
    in_child(case_format);
    in_child(case_memory);
    in_child(case_flexible);
    in_child(case_late);
    in_child(case_double);
    in_child(case_limit);
    in_child(case_faster);
    in_child(case_faster_asked);
    in_child(case_queue);
    in_child(case_rates);
    in_child(case_target_60);
    in_child(case_vrr);
    in_child(case_vrr_count);
    in_child(case_vrr_full);
    in_child(case_two_buffers);
    in_child(case_fg_refused);
    in_child(case_fg_memory);
    in_child(case_fg_less);
    in_child(case_fg_no_pack);
    in_child(case_fg_no_offer);
    in_child(case_fg_grows);
    in_child(case_fg_sizes);
    in_child(case_fg_bad_pack);
    in_child(case_fg_late);
    in_child(case_fg_functions);
    in_child(case_fg_breaks);
    in_child(case_fg_room);
    in_child(case_fg_room_bare);
    in_child(case_fg_slow);
    in_child(case_fg_fewer);
    in_child(case_fg_stall);
    in_child(case_stage_buffers);
    in_child(case_stage_jump);
    in_child(case_stage_copy);
    in_child(case_stage_generate);
    in_child(case_stage_off);
    printf("test_ingame: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
