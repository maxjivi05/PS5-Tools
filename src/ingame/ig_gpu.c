#include "ig_gpu.h"
#include "ig_color.h"

#define TILE 128u
#define TILE_BYTES 0x10000u

#define FORMAT_BGRA8 0x8000000000000000ull
#define FORMAT_RGBA8 0x8000000022000000ull
#define FORMAT_RGB10_PQ 0x8100070422000000ull

#define IMG_RGBA8 56u
#define IMG_RGB10A2 50u
#define SELECT_RGBA 0xfacu

uint64_t ig_tiled_bytes(uint32_t width, uint32_t height)
{
    return (uint64_t)((width + TILE - 1) / TILE) * ((height + TILE - 1) / TILE) * TILE_BYTES;
}

uint64_t ig_tiled_offset(uint32_t width, uint32_t x, uint32_t y)
{
    uint64_t tile = (uint64_t)(y / TILE) * ((width + TILE - 1) / TILE) + x / TILE;
    x &= TILE - 1;
    y &= TILE - 1;
    uint32_t in_x = ((x << 2) & 0x0c) ^ ((x << 5) & 0x380) ^ ((x << 4) & 0x400) ^ ((x << 6) & 0x800) ^ ((x << 9) & 0xa000);
    uint32_t in_y = ((y << 4) & 0x70) ^ ((y << 5) & 0xf00) ^ ((y << 9) & 0x1000) ^ ((y << 8) & 0x4000);
    return tile * TILE_BYTES + (in_x ^ in_y);
}

ig_why ig_surface_read(ig_surface *s, const ig_video_buffer *buffers, uint32_t count, const ig_video_attribute *a)
{
    *s = (ig_surface){0};
    if (!buffers || !a || !count || count > IG_BUFFERS)
        return IG_WHY_LAYOUT;
    if (a->format == FORMAT_RGBA8)
        s->color = IG_COLOR_RGBA;
    else if (a->format == FORMAT_BGRA8)
        s->color = IG_COLOR_BGRA;
    else if (a->format == FORMAT_RGB10_PQ)
        s->color = IG_COLOR_PQ;
    else
        return IG_WHY_FORMAT;
    if (a->dcc_control || a->dcc_clear)
        return IG_WHY_COMPRESSED;
    uint32_t w = a->width, h = a->height, wide = (w + TILE - 1) / TILE * TILE;
    if (w < 1280 || w > 3840 || h < 720 || h > 2160 || w % 8)
        return IG_WHY_SIZE;
    if (a->tiling || (a->pitch && a->pitch != w && a->pitch != wide))
        return IG_WHY_LAYOUT;
    uint64_t bytes = ig_tiled_bytes(w, h);
    for (uint32_t i = 0; i < count; i++) {
        if (buffers[i].meta)
            return IG_WHY_COMPRESSED;
        if (!buffers[i].data || buffers[i].data % TILE_BYTES)
            return IG_WHY_LAYOUT;
        for (uint32_t k = 0; k < i; k++) {
            uint64_t p = buffers[k].data, q = buffers[i].data, gap = p > q ? p - q : q - p;
            if (gap && gap < bytes)
                return IG_WHY_LAYOUT;
        }
        s->address[i] = buffers[i].data;
    }
    s->count = count;
    s->width = w;
    s->height = h;
    return IG_WHY_NONE;
}

#define VGPR 256u
#define EXEC 126u
#define VCC 106u
#define IMM(n) (128u + (n))
#define ONE_F 242u

static uint32_t sop2(uint32_t op, uint32_t dst, uint32_t a, uint32_t b)
{
    return 0x80000000u | op << 23 | dst << 16 | b << 8 | a;
}

static uint32_t vop2(uint32_t op, uint32_t dst, uint32_t a, uint32_t vb)
{
    return op << 25 | dst << 17 | vb << 9 | a;
}

static uint32_t *vop3(uint32_t *p, uint32_t op, uint32_t dst, uint32_t a, uint32_t b, uint32_t c)
{
    *p++ = 0xd4000000u | op << 16 | dst;
    *p++ = a | b << 9 | c << 18;
    return p;
}

static uint32_t *image(uint32_t *p, uint32_t op, uint32_t glc, uint32_t data, uint32_t at, uint32_t desc)
{
    *p++ = 0xf0000000u | op << 18 | glc << 13 | 1u << 12 | 0xfu << 8 | 1u << 3;
    *p++ = (desc / 4) << 16 | data << 8 | at;
    return p;
}

void ig_shader(uint32_t code[IG_CODE_WORDS])
{
    enum { S_AND = 0x0e, S_LSHL = 0x1e, V_ADD_U32 = 0x25, V_SUB_F32 = 0x04, V_MUL_LO = 0x169, V_FMA = 0x14b };
    const uint32_t wait_loads = 0xbf8c3f70u, end = 0xbf810000u, pad = 0xbf9f0000u;
    uint32_t *p = code;
    *p++ = sop2(S_LSHL, 16, 16, IMM(3));
    *p++ = sop2(S_LSHL, 17, 17, IMM(3));
    *p++ = vop2(V_ADD_U32, 0, 16, 0);
    *p++ = vop2(V_ADD_U32, 1, 17, 1);
    p = vop3(p, V_MUL_LO, 2, VGPR + 1, 14, 0);
    *p++ = vop2(V_ADD_U32, 2, VGPR + 2, 0);
    *p++ = 0xe0000000u | 3u << 18 | 1u << 13;
    *p++ = IMM(0) << 24 | (8u / 4) << 16 | 4u << 8 | 2u;
    *p++ = vop2(V_ADD_U32, 0, 12, 0);
    *p++ = vop2(V_ADD_U32, 1, 13, 1);
    *p++ = wait_loads;
    *p++ = 0x7c000000u | 0x0du << 17 | 7u << 9 | IMM(0);
    *p++ = sop2(S_AND, EXEC, EXEC, VCC);
    p = image(p, 0, 0, 8, 0, 0);
    *p++ = vop2(V_SUB_F32, 7, ONE_F, 7);
    *p++ = wait_loads;
    for (uint32_t i = 0; i < 3; i++)
        p = vop3(p, V_FMA, 8 + i, VGPR + 8 + i, VGPR + 7, VGPR + 4 + i);
    p = image(p, 8, 1, 8, 0, 0);
    *p++ = end;
    while (p < code + IG_CODE_WORDS)
        *p++ = pad;
}

static void put(ig_words *w, uint32_t v)
{
    if (w->count < IG_WORDS_MAX)
        w->word[w->count++] = v;
    else
        w->overflow = 1;
}

static void address(ig_words *w, uint64_t at)
{
    put(w, (uint32_t)at);
    put(w, (uint32_t)(at >> 32));
}

static void release(ig_words *w, uint32_t event, uint64_t at, uint32_t value)
{
    put(w, 0xc0064900u);
    put(w, event);
    put(w, 0x20000000u);
    address(w, at);
    put(w, value);
    put(w, 0);
    put(w, 0);
}

void ig_emit_barrier(ig_words *w, uint64_t fence, uint32_t value)
{
    release(w, 0x0000c52du, fence, value);
    put(w, 0xc0079300u);
    put(w, 0x06000115u);
    address(w, fence);
    put(w, value);
    put(w, 0);
    put(w, 0xffffffffu);
    put(w, 0xffffffffu);
    put(w, 0x40u);
}

void ig_emit_done(ig_words *w, uint64_t marker, uint32_t value)
{
    release(w, 0x0030c528u, marker, value);
}

static void registers(ig_words *w, uint32_t reg, const uint32_t *v, uint32_t count)
{
    put(w, 0xc0007600u | count << 16);
    put(w, (reg - 0xb000u) / 4u);
    for (uint32_t i = 0; i < count; i++)
        put(w, v[i]);
}

void ig_emit_overlay(ig_words *w, const ig_surface *s, uint32_t index, uint64_t code, uint64_t pixels, uint32_t x, uint32_t y, uint32_t width,
                     uint32_t height)
{
    const uint64_t to = s->address[index];
    const uint32_t w1 = s->width - 1, h1 = s->height - 1, format = s->color == IG_COLOR_PQ ? IMG_RGB10A2 : IMG_RGBA8;
    const uint32_t user[16] = {
        (uint32_t)(to >> 8),
        format << 20 | (w1 & 3u) << 30 | (uint32_t)(to >> 40),
        w1 >> 2 | h1 << 14 | 0x80000000u,
        0x90000000u | 0x01b00000u | SELECT_RGBA,
        0,
        0x00400000u,
        0,
        0,
        (uint32_t)pixels,
        (uint32_t)(pixels >> 32) | 4u << 16,
        width * height,
        SELECT_RGBA | IMG_RGBA8 << 12 | 1u << 24,
        x,
        y,
        width,
        0,
    };
    const uint32_t zero[4] = {0}, all[2] = {0xffffffffu, 0xffffffffu}, group[3] = {8, 8, 1}, program[2] = {(uint32_t)(code >> 8), (uint32_t)(code >> 40)};
    const uint32_t setup[2] = {0x602c0001u, 16u << 1 | 1u << 7 | 1u << 8 | 1u << 11};
    registers(w, 0xb810u, zero, 3);
    registers(w, 0xb81cu, group, 3);
    registers(w, 0xb830u, program, 2);
    registers(w, 0xb848u, setup, 2);
    registers(w, 0xb854u, zero, 1);
    registers(w, 0xb8a0u, zero, 1);
    registers(w, 0xb900u, user, 16);
    registers(w, 0xb858u, all, 2);
    registers(w, 0xb864u, zero, 2);
    registers(w, 0xb890u, zero, 4);
    put(w, 0xc0031500u);
    put(w, width / 8);
    put(w, height / 8);
    put(w, 1);
    put(w, 0x8041u);
    put(w, 0xc0004600u);
    put(w, 0x407u);
}

static uint32_t to_pq(uint32_t v)
{
    uint32_t a = v >> 24, out = a << 24;
    if (!a)
        return 0;
    float in[3], mix[3];
    for (int i = 0; i < 3; i++) {
        uint32_t code = (((v >> (i * 8)) & 255) * 255 + a / 2) / a;
        in[i] = ig_linear[code > 255 ? 255 : code];
    }
    mix[0] = 0.6274f * in[0] + 0.3293f * in[1] + 0.0433f * in[2];
    mix[1] = 0.0691f * in[0] + 0.9195f * in[1] + 0.0114f * in[2];
    mix[2] = 0.0164f * in[0] + 0.0880f * in[1] + 0.8956f * in[2];
    for (int i = 0; i < 3; i++) {
        int at = (int)(__builtin_sqrtf(mix[i]) * 1023.0f + 0.5f);
        out |= (ig_pq[at > 1023 ? 1023 : at] * a + 127) / 255 << (i * 8);
    }
    return out;
}

void ig_convert(uint32_t *px, size_t count, ig_color color)
{
    uint32_t last = 0, made = 0;
    for (size_t i = 0; color == IG_COLOR_BGRA && i < count; i++) {
        uint32_t v = px[i];
        px[i] = (v & 0xff00ff00u) | (v >> 16 & 255) | (v & 255) << 16;
    }
    for (size_t i = 0; color == IG_COLOR_PQ && i < count; i++) {
        if (px[i] != last) {
            last = px[i];
            made = to_pq(last);
        }
        px[i] = made;
    }
}
