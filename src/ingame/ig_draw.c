#include "ig_draw.h"
#include "ig_font_data.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static int floor_int(float v)
{
    int i = (int)v;
    return (float)i > v ? i - 1 : i;
}

static int ceil_int(float v)
{
    int i = (int)v;
    return (float)i < v ? i + 1 : i;
}

static float minf(float a, float b)
{
    return a < b ? a : b;
}

static float maxf(float a, float b)
{
    return a > b ? a : b;
}

static float absf(float a)
{
    return a < 0 ? -a : a;
}

static uint32_t div255(uint32_t v)
{
    v += 128;
    return (v + (v >> 8)) >> 8;
}

static void blend(uint32_t *dst, uint32_t rgb, uint32_t a)
{
    if (!a)
        return;
    uint32_t d = *dst, inv = 255 - a, out = 0;
    for (int s = 0; s < 24; s += 8)
        out |= (div255(((rgb >> (16 - s)) & 255) * a) + div255(((d >> s) & 255) * inv)) << s;
    *dst = out | (a + div255((d >> 24) * inv)) << 24;
}

static uint32_t cover(float v)
{
    return v <= 0 ? 0 : v >= 1 ? 255 : (uint32_t)(v * 255.0f + 0.5f);
}

void ig_clear(ig_canvas *c)
{
    for (int y = c->y0; y < c->y1; y++)
        for (int x = 0; x < c->w; x++)
            c->px[(size_t)y * c->w + x] = 0;
}

void ig_rect(ig_canvas *c, int x, int y, int w, int h, uint32_t color)
{
    int x1 = x + w > c->w ? c->w : x + w, y1 = y + h > c->y1 ? c->y1 : y + h;
    if (x < 0)
        x = 0;
    if (y < c->y0)
        y = c->y0;
    for (; y < y1; y++)
        for (int i = x; i < x1; i++)
            blend(&c->px[(size_t)y * c->w + i], color, color >> 24);
}

void ig_round(ig_canvas *c, float x, float y, float w, float h, float r, uint32_t color)
{
    int xa = floor_int(x), xb = ceil_int(x + w), ya = floor_int(y), yb = ceil_int(y + h);
    xa = xa < 0 ? 0 : xa;
    xb = xb > c->w ? c->w : xb;
    ya = ya < c->y0 ? c->y0 : ya;
    yb = yb > c->y1 ? c->y1 : yb;
    float hx = w / 2, hy = h / 2, cx = x + hx, cy = y + hy;
    r = minf(r, minf(hx, hy));
    for (int py = ya; py < yb; py++)
        for (int px = xa; px < xb; px++) {
            float dx = absf(px + 0.5f - cx) - (hx - r), dy = absf(py + 0.5f - cy) - (hy - r);
            float ox = maxf(dx, 0), oy = maxf(dy, 0);
            float d = __builtin_sqrtf(ox * ox + oy * oy) + minf(maxf(dx, dy), 0) - r;
            blend(&c->px[(size_t)py * c->w + px], color, div255(cover(0.5f - d) * (color >> 24)));
        }
}

static float graph_y(const uint16_t *values, int n, int head, uint32_t top, float at, float y, float h)
{
    int i = (int)at;
    i = i > n - 2 ? n - 2 : i;
    float a = values[(head + i) % n], b = values[(head + i + 1) % n], v = a + (b - a) * (at - i);
    return y + h - minf(v, (float)top) / (float)top * h;
}

void ig_graph(ig_canvas *c, float x, float y, float w, float h, float thick, const uint16_t *values, int n, int head, uint32_t top, uint32_t color)
{
    int xa = floor_int(x), xb = floor_int(x + w);
    float step = (n - 1) / w;
    for (int px = xa < 0 ? 0 : xa; px < xb && px < c->w; px++) {
        float t0 = maxf((px - x) * step, 0), t1 = minf((px + 1 - x) * step, (float)(n - 1));
        float lo = graph_y(values, n, head, top, t0, y, h), hi = lo;
        for (int i = (int)t0 + 1; i <= (int)t1 && i < n; i++) {
            float v = graph_y(values, n, head, top, (float)i, y, h);
            lo = minf(lo, v);
            hi = maxf(hi, v);
        }
        float e = graph_y(values, n, head, top, t1, y, h);
        lo = minf(lo, e) - thick / 2;
        hi = maxf(hi, e) + thick / 2;
        int ya = floor_int(lo), yb = ceil_int(hi);
        for (int py = ya < c->y0 ? c->y0 : ya; py < yb && py < c->y1; py++)
            blend(&c->px[(size_t)py * c->w + px], color, div255(cover(minf(hi, py + 1.0f) - maxf(lo, (float)py)) * (color >> 24)));
    }
}

static float segment(float px, float py, float ax, float ay, float bx, float by)
{
    float dx = bx - ax, dy = by - ay, t = ((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy);
    t = maxf(0, minf(1, t));
    float ex = px - ax - t * dx, ey = py - ay - t * dy;
    return __builtin_sqrtf(ex * ex + ey * ey);
}

void ig_symbol(ig_canvas *c, int symbol, float cx, float cy, float r, float thick, uint32_t color)
{
    float reach = r + thick + 1;
    int ya = floor_int(cy - reach), yb = ceil_int(cy + reach), xa = floor_int(cx - reach), xb = ceil_int(cx + reach);
    for (int py = ya < c->y0 ? c->y0 : ya; py < yb && py < c->y1; py++)
        for (int px = xa < 0 ? 0 : xa; px < xb && px < c->w; px++) {
            float x = px + 0.5f - cx, y = py + 0.5f - cy, d;
            if (symbol == IG_SYM_CROSS) {
                d = minf(segment(x, y, -r, -r, r, r), segment(x, y, -r, r, r, -r)) - thick / 2;
            } else if (symbol == IG_SYM_CIRCLE) {
                d = absf(__builtin_sqrtf(x * x + y * y) - r) - thick / 2;
            } else {
                float along = symbol == IG_SYM_LEFT ? -x : symbol == IG_SYM_RIGHT ? x : symbol == IG_SYM_UP ? -y : y;
                float across = symbol == IG_SYM_LEFT || symbol == IG_SYM_RIGHT ? y : x;
                d = maxf(-r * 0.6f - along, (along * 1.0f + absf(across) * 1.25f - r * 0.75f) * 0.62f);
            }
            blend(&c->px[(size_t)py * c->w + px], color, div255(cover(0.5f - d) * (color >> 24)));
        }
}

static uint32_t next_code(const char **text)
{
    const uint8_t *p = (const uint8_t *)*text;
    uint32_t c = *p++;
    int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
    if (more)
        c &= 0x3fu >> more;
    for (; more && (*p & 0xc0) == 0x80; more--)
        c = c << 6 | (*p++ & 0x3f);
    *text = (const char *)p;
    return c;
}

static const ig_glyph *find(int font, uint32_t code, const int16_t **points)
{
    const ig_glyph *g = font == IG_FONT_MONO ? ig_mono_glyphs : ig_sans_glyphs;
    int lo = 0, hi = (int)(font == IG_FONT_MONO ? COUNT(ig_mono_glyphs) : COUNT(ig_sans_glyphs)) - 1;
    *points = font == IG_FONT_MONO ? ig_mono_points : ig_sans_points;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (g[mid].code == code)
            return &g[mid];
        if (g[mid].code < code)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

static void edge(float *a, int w, int h, float x0, float y0, float x1, float y1)
{
    if (y0 == y1)
        return;
    float dir = 1;
    if (y0 > y1) {
        float t = x0;
        x0 = x1;
        x1 = t;
        t = y0;
        y0 = y1;
        y1 = t;
        dir = -1;
    }
    float dxdy = (x1 - x0) / (y1 - y0), x = x0;
    for (int y = (int)y0; y < h && y < ceil_int(y1); y++) {
        float *row = a + (size_t)y * w;
        float dy = minf(y + 1.0f, y1) - maxf((float)y, y0), next = x + dxdy * dy, d = dy * dir;
        float lo = maxf(minf(x, next), 0), hi = maxf(maxf(x, next), 0);
        int i = (int)lo, j = ceil_int(hi);
        if (j >= w)
            return;
        if (j <= i + 1) {
            float m = 0.5f * (lo + hi) - i;
            row[i] += d - d * m;
            row[i + 1] += d * m;
        } else {
            float s = 1 / (hi - lo), f = lo - i, first = 0.5f * s * (1 - f) * (1 - f), g = hi - j + 1, last = 0.5f * s * g * g;
            row[i] += d * first;
            if (j == i + 2) {
                row[i + 1] += d * (1 - first - last);
            } else {
                float second = s * (1.5f - f);
                row[i + 1] += d * (second - first);
                for (int k = i + 2; k < j - 1; k++)
                    row[k] += d * s;
                row[j - 1] += d * (1 - (second + (j - i - 3) * s) - last);
            }
            row[j] += d * last;
        }
        x = next;
    }
}

static const ig_cached *glyph(ig_font *f, int font, uint32_t size, uint32_t code)
{
    uint32_t key = code | size << 16 | (uint32_t)font << 31;
    for (uint32_t i = 0; i < f->count; i++)
        if (f->glyph[i].key == key)
            return &f->glyph[i];
    const int16_t *p;
    const ig_glyph *g = find(font, code, &p);
    if (!g)
        return NULL;
    p += g->at;
    float scale = size / 4000.0f, xl = 1e9f, xh = -1e9f, yl = 1e9f, yh = -1e9f;
    for (int i = 0; i < g->count;) {
        int n = p[i] == 2 ? 2 : 1;
        for (int k = 0; k < n; k++) {
            float x = p[i + 1 + k * 2] * scale, y = -p[i + 2 + k * 2] * scale;
            xl = minf(xl, x);
            xh = maxf(xh, x);
            yl = minf(yl, y);
            yh = maxf(yh, y);
        }
        i += 1 + n * 2;
    }
    if (f->count == IG_ATLAS_GLYPHS)
        f->count = f->used = 0;
    ig_cached *e = &f->glyph[f->count];
    *e = (ig_cached){.key = key};
    if (g->count) {
        int ox = floor_int(xl), oy = floor_int(yl), w = ceil_int(xh) - ox + 1, h = ceil_int(yh) - oy + 1;
        if (w > IG_GLYPH_BOX || h > IG_GLYPH_BOX)
            return NULL;
        if (f->used + (uint32_t)(w * h) > IG_ATLAS_BYTES) {
            f->count = f->used = 0;
            e = &f->glyph[0];
        }
        int stride = w + 2;
        for (int i = 0; i < stride * h; i++)
            f->cover[i] = 0;
        float sx = 0, sy = 0, x = 0, y = 0;
        for (int i = 0; i < g->count;) {
            float ax = p[i + 1] * scale - ox, ay = -p[i + 2] * scale - oy;
            if (p[i] == 0) {
                edge(f->cover, stride, h, x, y, sx, sy);
                x = sx = ax;
                y = sy = ay;
                i += 3;
            } else if (p[i] == 1) {
                edge(f->cover, stride, h, x, y, ax, ay);
                x = ax;
                y = ay;
                i += 3;
            } else {
                float bx = p[i + 3] * scale - ox, by = -p[i + 4] * scale - oy, fx = x, fy = y;
                int steps = size > 160 ? 8 : 5;
                for (int k = 1; k <= steps; k++) {
                    float t = (float)k / steps, u = 1 - t;
                    float nx = u * u * fx + 2 * u * t * ax + t * t * bx, ny = u * u * fy + 2 * u * t * ay + t * t * by;
                    edge(f->cover, stride, h, x, y, nx, ny);
                    x = nx;
                    y = ny;
                }
                i += 5;
            }
        }
        edge(f->cover, stride, h, x, y, sx, sy);
        *e = (ig_cached){key, f->used, (int16_t)ox, (int16_t)oy, (int16_t)w, (int16_t)h};
        for (int r = 0; r < h; r++) {
            float sum = 0;
            for (int k = 0; k < w; k++) {
                sum += f->cover[r * stride + k];
                f->atlas[f->used++] = (uint8_t)cover(absf(sum));
            }
        }
    }
    f->count++;
    return e;
}

float ig_text(ig_font *f, ig_canvas *c, int font, float size, float x, float baseline, const char *text, uint32_t color)
{
    uint32_t quarter = (uint32_t)(size * 4 + 0.5f);
    int by = floor_int(baseline + 0.5f), top = by - (int)(size * 1.3f), low = by + (int)(size * 0.5f);
    int visible = low >= c->y0 && top < c->y1;
    while (*text) {
        const int16_t *points;
        uint32_t code = next_code(&text);
        const ig_glyph *g = find(font, code, &points);
        if (!g)
            continue;
        const ig_cached *e = visible ? glyph(f, font, quarter, code) : NULL;
        int gx = floor_int(x + 0.5f);
        for (int r = 0; e && r < e->h; r++) {
            int py = by + e->y + r;
            if (py < c->y0 || py >= c->y1)
                continue;
            for (int k = 0; k < e->w; k++) {
                int px = gx + e->x + k;
                if (px >= 0 && px < c->w)
                    blend(&c->px[(size_t)py * c->w + px], color, div255(f->atlas[e->at + (uint32_t)(r * e->w + k)] * (color >> 24)));
            }
        }
        x += g->advance * size / 1000.0f;
    }
    return x;
}

float ig_text_width(int font, float size, const char *text)
{
    float w = 0;
    while (*text) {
        const int16_t *points;
        const ig_glyph *g = find(font, next_code(&text), &points);
        if (g)
            w += g->advance * size / 1000.0f;
    }
    return w;
}
