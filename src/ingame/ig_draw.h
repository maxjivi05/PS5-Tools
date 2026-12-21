#ifndef PS5T_IG_DRAW_H
#define PS5T_IG_DRAW_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint16_t code;
    uint16_t advance;
    uint32_t at;
    uint16_t count;
} ig_glyph;

typedef struct {
    uint32_t *px;
    int w;
    int h;
    int y0;
    int y1;
} ig_canvas;

#define IG_GLYPH_BOX 112
#define IG_ATLAS_BYTES (384 * 1024)
#define IG_ATLAS_GLYPHS 512

enum { IG_FONT_MONO, IG_FONT_SANS };
enum { IG_SYM_CROSS, IG_SYM_CIRCLE, IG_SYM_LEFT, IG_SYM_RIGHT, IG_SYM_UP, IG_SYM_DOWN };

typedef struct {
    uint32_t key;
    uint32_t at;
    int16_t x;
    int16_t y;
    int16_t w;
    int16_t h;
} ig_cached;

typedef struct {
    float cover[(IG_GLYPH_BOX + 4) * (IG_GLYPH_BOX + 2)];
    ig_cached glyph[IG_ATLAS_GLYPHS];
    uint32_t count;
    uint32_t used;
    uint8_t atlas[IG_ATLAS_BYTES];
} ig_font;

static inline uint32_t ig_rgb(uint32_t rgb, uint32_t alpha)
{
    return (rgb & 0xffffffu) | alpha << 24;
}

void ig_clear(ig_canvas *c);
void ig_rect(ig_canvas *c, int x, int y, int w, int h, uint32_t color);
void ig_round(ig_canvas *c, float x, float y, float w, float h, float r, uint32_t color);
void ig_graph(ig_canvas *c, float x, float y, float w, float h, float thick, const uint16_t *values, int n, int head, uint32_t top, uint32_t color);
void ig_symbol(ig_canvas *c, int symbol, float cx, float cy, float r, float thick, uint32_t color);
float ig_text(ig_font *f, ig_canvas *c, int font, float size, float x, float baseline, const char *text, uint32_t color);
float ig_text_width(int font, float size, const char *text);

#endif
