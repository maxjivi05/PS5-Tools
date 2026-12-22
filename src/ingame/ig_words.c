#include "ig_words.h"

#define TILE 128u
#define TILE_BYTES 0x10000u
#define ROW_ALIGN 256u
#define IMAGE_MAX 16384u

static const struct {
    uint8_t bytes;
    uint8_t number;
    uint16_t select;
} g_formats[IG_F_COUNT] = {
    [IG_F_RGBA8] = {4, 56, 0xfac}, [IG_F_R8] = {1, 1, 0x204},      [IG_F_RGBA16F] = {8, 71, 0xfac},
    [IG_F_RG16F] = {4, 29, 0x22c}, [IG_F_R16F] = {2, 13, 0x204}, [IG_F_RGB10A2] = {4, 50, 0xfac},
};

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

int ig_image_linear(ig_image *image, uint32_t format, uint32_t width, uint32_t height)
{
    if (format >= IG_F_COUNT || !width || !height || width > IMAGE_MAX || height > IMAGE_MAX)
        return -1;
    uint32_t texel = g_formats[format].bytes, row = (width * texel + ROW_ALIGN - 1) / ROW_ALIGN * ROW_ALIGN;
    *image = (ig_image){.bytes = (uint64_t)row * height, .width = width, .height = height, .pitch = row / texel, .format = (uint8_t)format};
    return 0;
}

ig_image ig_image_tiled(uint64_t address, uint32_t format, uint32_t width, uint32_t height)
{
    return (ig_image){.address = address, .bytes = ig_tiled_bytes(width, height), .width = width, .height = height, .format = (uint8_t)format, .tiled = 1};
}

void ig_describe_image(uint32_t out[8], const ig_image *image)
{
    uint32_t w1 = image->width - 1, h1 = image->height - 1;
    out[0] = (uint32_t)(image->address >> 8);
    out[1] = (uint32_t)g_formats[image->format].number << 20 | (w1 & 3u) << 30 | (uint32_t)(image->address >> 40);
    out[2] = w1 >> 2 | h1 << 14 | 0x80000000u;
    out[3] = 0x90000000u | (image->tiled ? 0x01b00000u : 0) | g_formats[image->format].select;
    out[4] = !image->tiled && image->pitch != image->width ? image->pitch - 1 : 0;
    out[5] = 0x00400000u;
    out[6] = 0;
    out[7] = 0;
}

void ig_describe_sampled(uint32_t out[12], const ig_image *image, int nearest, int zero_edge)
{
    ig_describe_image(out, image);
    out[8] = (zero_edge ? 6u : 2u) * 0x49u;
    out[9] = 0x00fff000u;
    out[10] = nearest ? 0x08000000u : 0x09500000u;
    out[11] = 0;
}

void ig_describe_block(uint32_t out[4], uint64_t address, uint32_t bytes)
{
    out[0] = (uint32_t)address;
    out[1] = (uint32_t)(address >> 32) | 16u << 16;
    out[2] = bytes / 16;
    out[3] = 0x0004dfacu;
}

static void put(ig_words *w, uint32_t v)
{
    if (w->count < w->max)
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

void ig_emit_call(ig_words *w, uint64_t target, uint32_t words)
{
    put(w, 0xc0023f00u);
    address(w, target);
    put(w, 0x0f200000u | (words & 0xfffffu));
}

static void registers(ig_words *w, uint32_t reg, const uint32_t *v, uint32_t count)
{
    put(w, 0xc0007600u | count << 16);
    put(w, (reg - 0xb000u) / 4u);
    for (uint32_t i = 0; i < count; i++)
        put(w, v[i]);
}

void ig_emit_dispatch(ig_words *w, const ig_dispatch *d)
{
    const uint32_t zero[4] = {0}, all[2] = {0xffffffffu, 0xffffffffu}, program[2] = {(uint32_t)(d->code >> 8), (uint32_t)(d->code >> 40)};
    registers(w, 0xb810u, zero, 3);
    registers(w, 0xb81cu, d->group, 3);
    registers(w, 0xb830u, program, 2);
    registers(w, 0xb848u, d->rsrc, 2);
    registers(w, 0xb854u, zero, 1);
    registers(w, 0xb8a0u, &d->rsrc[2], 1);
    if (d->user_count)
        registers(w, 0xb900u, d->user, d->user_count);
    registers(w, 0xb858u, all, 2);
    registers(w, 0xb864u, zero, 2);
    registers(w, 0xb890u, zero, 4);
    put(w, 0xc0031500u);
    put(w, d->x);
    put(w, d->y);
    put(w, 1);
    put(w, 0x41u | (d->wave32 ? 0x8000u : 0));
    if (d->flush) {
        put(w, 0xc0004600u);
        put(w, 0x407u);
    }
}
