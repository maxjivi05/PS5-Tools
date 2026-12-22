#include "ig_ui.h"
#include "ig_pad.h"
#include "ig_text.h"

#define SURFACE 0x121417u
#define ACCENT 0x1a9fffu
#define GRAPH 0x5cb8ffu
#define VALUE 0xf2f5f9u
#define DIM 0x9aa4b2u
#define CPU 0x58a6ffu
#define GPU 0x5ee08au
#define SOC 0xffab5eu
#define POWER 0x4dd0e1u
#define FAN 0xc98bffu
#define MEMORY 0xff7bc0u

#define STRIP_SP (40.0f / 26.0f)
#define MENU_W 560
#define MENU_HEAD 72
#define MENU_ROW 44
#define MENU_FOOT 56
#define MENU_ROWS 11
#define MENU_H (MENU_HEAD + MENU_ROW * MENU_ROWS + MENU_FOOT)

enum { ROW_FG, ROW_FG_MODEL, ROW_FG_TARGET, ROW_HUD, ROW_READINGS, ROW_POSITION, ROW_OPACITY, ROW_SIZE, ROW_SHORTCUT, ROW_HOLD, ROW_CLOSE, ROW_COUNT };

typedef struct {
    char text[24];
    uint32_t color;
    float size;
} span;

static const char *word(const ig_view *v, int id)
{
    uint32_t lang = v->language < IG_LANG_COUNT ? v->language : IG_LANG_EN;
    return ig_text_bytes + ig_text_at[lang][id];
}

static uint32_t align8(uint32_t v)
{
    return (v + 7) & ~7u;
}

static char *put_text(char *o, const char *s)
{
    while (*s)
        *o++ = *s++;
    *o = 0;
    return o;
}

static char *put_num(char *o, uint32_t v)
{
    char t[12];
    int n = 0;
    do
        t[n++] = (char)('0' + v % 10);
    while ((v /= 10) != 0);
    while (n)
        *o++ = t[--n];
    *o = 0;
    return o;
}

static void put_value(char *o, int32_t v)
{
    if (v < 0)
        put_text(o, "\xe2\x80\x93");
    else
        put_num(o, (uint32_t)v);
}

void ig_strip_box(uint32_t screen_w, uint32_t screen_h, uint32_t size, uint32_t *w, uint32_t *h)
{
    *w = screen_w;
    *h = align8((uint32_t)(26.0f * STRIP_SP * (float)size / 100.0f * (float)screen_h / 1080.0f));
}

void ig_menu_box(uint32_t screen_h, uint32_t *w, uint32_t *h)
{
    *w = align8(MENU_W * screen_h / 1080);
    *h = align8(MENU_H * screen_h / 1080);
}

static void mark(ig_canvas *c, float x, float y, float h)
{
    float w = h * 1.45f;
    ig_round(c, x, y + h * 0.1f, w, h * 0.72f, h * 0.36f, ig_rgb(VALUE, 255));
    ig_round(c, x, y + h * 0.42f, h * 0.5f, h * 0.54f, h * 0.24f, ig_rgb(VALUE, 255));
    ig_round(c, x + w - h * 0.5f, y + h * 0.42f, h * 0.5f, h * 0.54f, h * 0.24f, ig_rgb(VALUE, 255));
    ig_round(c, x + h * 0.23f, y + h * 0.375f, h * 0.36f, h * 0.13f, h * 0.02f, ig_rgb(SURFACE, 255));
    ig_round(c, x + h * 0.345f, y + h * 0.26f, h * 0.13f, h * 0.36f, h * 0.02f, ig_rgb(SURFACE, 255));
    ig_round(c, x + w - h * 0.54f, y + h * 0.29f, h * 0.3f, h * 0.3f, h * 0.15f, ig_rgb(ACCENT, 255));
}

static float spans_width(const span *s, int n)
{
    float w = 0;
    for (int i = 0; i < n; i++)
        w += ig_text_width(IG_FONT_MONO, s[i].size, s[i].text);
    return w;
}

static void add(span *s, int *n, const char *text, uint32_t color, float size)
{
    put_text(s[*n].text, text);
    s[*n].color = color;
    s[(*n)++].size = size;
}

static void add_value(span *s, int *n, int32_t v, const char *unit, float size)
{
    char t[24];
    put_value(t, v);
    add(s, n, " ", DIM, size * 0.6f);
    add(s, n, t, v < 0 ? DIM : VALUE, size);
    add(s, n, unit, DIM, size * 0.8f);
}

static void glow(ig_font *f, ig_canvas *c, float size, float x, float base, const char *text, float reach)
{
    for (int dy = -2; dy <= 2; dy++)
        for (int dx = -2; dx <= 2; dx++)
            if (dx * dx + dy * dy <= 5)
                ig_text(f, c, IG_FONT_MONO, size, x + dx * reach, base + dy * reach, text, ig_rgb(GRAPH, dx * dx + dy * dy <= 2 ? 16 : 9));
}

static int shown(const ig_view *v, int reading)
{
    return (v->settings.readings >> reading) & 1;
}

static int strip_item(const ig_view *v, int item, span *s, float row)
{
    int n = 0;
    if (item == IG_R_LOW1) {
        add(s, &n, "1%", DIM, row);
        add_value(s, &n, v->low1_x10 ? (int32_t)((v->low1_x10 + 5) / 10) : -1, "", row);
    } else if (item == IG_R_CPU) {
        add(s, &n, "CPU", CPU, row);
        if (shown(v, IG_R_CPU))
            add_value(s, &n, v->sensors.cpu_pct, "%", row);
        if (shown(v, IG_R_CPU_TEMP))
            add_value(s, &n, v->sensors.cpu_c, "\xc2\xb0" "C", row);
    } else if (item == IG_R_SOC_TEMP) {
        add(s, &n, "SoC", SOC, row);
        add_value(s, &n, v->sensors.soc_c, "\xc2\xb0" "C", row);
    } else if (item == IG_R_GPU_CLOCK) {
        add(s, &n, "GPU", GPU, row);
        add_value(s, &n, v->sensors.gpu_mhz, "MHz", row);
    } else if (item == IG_R_POWER) {
        add(s, &n, "PWR", POWER, row);
        add_value(s, &n, v->sensors.power_w, "W", row);
    } else if (item == IG_R_FAN) {
        add(s, &n, "FAN", FAN, row);
        add_value(s, &n, v->sensors.fan_pct, "%", row);
    } else if (item == IG_R_MEMORY) {
        add(s, &n, "MEM", MEMORY, row);
        add_value(s, &n, v->free_mb, "MB", row);
    }
    return n;
}

void ig_draw_strip(ig_font *f, ig_canvas *c, const ig_view *v, uint32_t screen_h)
{
    float sp = STRIP_SP * (float)v->settings.size / 100.0f * (float)screen_h / 1080.0f;
    float row = 11.5f * sp, fps = 15.0f * sp, gap = 13.0f * sp, mid = c->h / 2.0f, base = mid + fps * 0.357f;
    uint32_t alpha = v->settings.opacity * 255 / 100;
    int line = (int)(0.7f * sp + 0.5f);
    line = line < 1 ? 1 : line;
    ig_clear(c);
    ig_rect(c, 0, 0, c->w, c->h, ig_rgb(SURFACE, alpha));
    ig_rect(c, 0, v->settings.position == IG_BOTTOM ? 0 : c->h - line, c->w, line, ig_rgb(ACCENT, 168));
    float x = 14.0f * sp, right = c->w - 14.0f * sp, tall = 13.0f * sp;
    mark(c, x, mid - tall / 2, tall);
    x += tall * 1.45f + 10.0f * sp;
    if (shown(v, IG_R_FPS)) {
        char t[24];
        put_value(t, v->fps_x10 ? (int32_t)((v->fps_x10 + 5) / 10) : -1);
        if (v->shown_x10) {
            char *o = t;
            while (*o)
                o++;
            put_num(put_text(o, "/"), (v->shown_x10 + 5) / 10);
        }
        glow(f, c, fps, x, base, t, 1.1f * sp);
        x = ig_text(f, c, IG_FONT_MONO, fps, x, base, t, ig_rgb(VALUE, 255));
        x = ig_text(f, c, IG_FONT_MONO, row * 0.8f, x + sp, base, "fps", ig_rgb(DIM, 255)) + gap;
    }
    if (shown(v, IG_R_GRAPH)) {
        float w = 72.0f * sp, h = 26.0f * sp * 0.55f;
        ig_graph(c, x, mid - h / 2, w, h, 1.6f * sp, v->graph, IG_GRAPH_FRAMES, (int)v->graph_head, IG_GRAPH_TOP, ig_rgb(GRAPH, 255));
        x += w + gap;
    }
    for (int i = IG_R_LOW1; i < IG_R_COUNT; i++) {
        span s[8];
        if (i == IG_R_CPU_TEMP || (i == IG_R_CPU ? !shown(v, IG_R_CPU) && !shown(v, IG_R_CPU_TEMP) : !shown(v, i)))
            continue;
        int n = strip_item(v, i, s, row);
        if (x + spans_width(s, n) > right)
            break;
        for (int k = 0; k < n; k++)
            x = ig_text(f, c, IG_FONT_MONO, s[k].size, x, base, s[k].text, ig_rgb(s[k].color, 255));
        x += gap;
    }
}

static uint32_t turn(uint32_t v, uint32_t count, int up)
{
    return up ? (v + 1) % count : (v + count - 1) % count;
}

static uint32_t slide(uint32_t v, uint32_t lo, uint32_t hi, uint32_t step, int up)
{
    if (up)
        return v + step > hi ? hi : v + step;
    return v < lo + step ? lo : v - step;
}

uint32_t ig_menu_key(ig_menu *m, ig_settings *s, uint32_t keys)
{
    uint32_t rows = m->page == IG_PAGE_READINGS ? IG_R_COUNT : ROW_COUNT, out = 0;
    ig_settings before = *s;
    if (keys & IG_KEY_UP) {
        m->row = turn(m->row, rows, 0);
        out |= IG_MENU_MOVED;
    }
    if (keys & IG_KEY_DOWN) {
        m->row = turn(m->row, rows, 1);
        out |= IG_MENU_MOVED;
    }
    if (keys & IG_KEY_BACK) {
        if (m->page == IG_PAGE_MAIN)
            return out | IG_MENU_CLOSE;
        m->page = IG_PAGE_MAIN;
        m->row = ROW_READINGS;
        return out | IG_MENU_MOVED;
    }
    int up = (keys & (IG_KEY_RIGHT | IG_KEY_OK)) != 0, ok = (keys & IG_KEY_OK) != 0;
    if (!up && !(keys & IG_KEY_LEFT))
        return out;
    if (m->page == IG_PAGE_READINGS) {
        s->readings ^= 1u << m->row;
        return out | IG_MENU_CHANGED;
    }
    if (m->row == ROW_FG)
        s->fg = !s->fg;
    else if (m->row == ROW_FG_MODEL)
        s->fg_model = turn(s->fg_model, IG_MODEL_COUNT, up);
    else if (m->row == ROW_FG_TARGET)
        s->fg_target = turn(s->fg_target, IG_TARGET_COUNT, up);
    else if (m->row == ROW_HUD)
        s->hud = !s->hud;
    else if (m->row == ROW_READINGS && up) {
        m->page = IG_PAGE_READINGS;
        m->row = 0;
        out |= IG_MENU_MOVED;
    } else if (m->row == ROW_POSITION)
        s->position = s->position == IG_TOP ? IG_BOTTOM : IG_TOP;
    else if (m->row == ROW_OPACITY)
        s->opacity = ok && s->opacity == IG_OPACITY_MAX ? IG_OPACITY_MIN : slide(s->opacity, IG_OPACITY_MIN, IG_OPACITY_MAX, IG_OPACITY_STEP, up);
    else if (m->row == ROW_SIZE)
        s->size = ok && s->size == IG_SIZE_MAX ? IG_SIZE_MIN : slide(s->size, IG_SIZE_MIN, IG_SIZE_MAX, IG_SIZE_STEP, up);
    else if (m->row == ROW_SHORTCUT)
        s->shortcut = turn(s->shortcut, IG_KEYS_COUNT, up);
    else if (m->row == ROW_HOLD)
        s->hold_ms = ok && s->hold_ms == IG_HOLD_MAX ? IG_HOLD_MIN : slide(s->hold_ms, IG_HOLD_MIN, IG_HOLD_MAX, IG_HOLD_STEP, up);
    else if (m->row == ROW_CLOSE && ok)
        return out | IG_MENU_CLOSE;
    return out | (ig_settings_same(&before, s) ? 0 : IG_MENU_CHANGED);
}

static float right_text(ig_font *f, ig_canvas *c, float size, float right, float base, const char *text, uint32_t color)
{
    float x = right - ig_text_width(IG_FONT_SANS, size, text);
    ig_text(f, c, IG_FONT_SANS, size, x, base, text, color);
    return x;
}

static void toggle(ig_canvas *c, float right, float mid, float u, int on)
{
    float w = 44 * u, h = 24 * u, k = 18 * u;
    ig_round(c, right - w, mid - h / 2, w, h, h / 2, on ? ig_rgb(ACCENT, 255) : ig_rgb(0x343a43, 255));
    ig_round(c, on ? right - k - 3 * u : right - w + 3 * u, mid - k / 2, k, k, k / 2, ig_rgb(on ? 0xffffff : DIM, 255));
}

static float choice(ig_font *f, ig_canvas *c, float right, float mid, float u, float base, const char *text, int here)
{
    uint32_t arrow = ig_rgb(here ? ACCENT : 0x4a525d, 255);
    ig_symbol(c, IG_SYM_RIGHT, right - 6 * u, mid, 7 * u, 0, arrow);
    float x = right_text(f, c, 19 * u, right - 20 * u, base, text, ig_rgb(VALUE, 255));
    ig_symbol(c, IG_SYM_LEFT, x - 14 * u, mid, 7 * u, 0, arrow);
    return x - 28 * u;
}

static void slider(ig_canvas *c, float right, float mid, float u, uint32_t v, uint32_t lo, uint32_t hi)
{
    float w = 120 * u, h = 5 * u, part = w * (float)(v - lo) / (float)(hi - lo);
    ig_round(c, right - w, mid - h / 2, w, h, h / 2, ig_rgb(0x343a43, 255));
    ig_round(c, right - w, mid - h / 2, part < h ? h : part, h, h / 2, ig_rgb(ACCENT, 255));
}

static void menu_row(ig_font *f, ig_canvas *c, const ig_view *v, int i, float top, float u)
{
    const ig_settings *s = &v->settings;
    int here = v->menu.row == (uint32_t)i, readings = v->menu.page == IG_PAGE_READINGS;
    float left = 34 * u, right = c->w - 34 * u, mid = top + MENU_ROW * u / 2, base = mid + 7 * u;
    if (here) {
        ig_round(c, 16 * u, top + 2 * u, c->w - 32 * u, (MENU_ROW - 4) * u, 12 * u, ig_rgb(ACCENT, 46));
        ig_round(c, 16 * u, top + 11 * u, 4 * u, (MENU_ROW - 22) * u, 2 * u, ig_rgb(ACCENT, 255));
    }
    static const uint8_t names[ROW_COUNT] = {IG_T_FG, IG_T_FG_MODEL, IG_T_FG_TARGET, IG_T_HUD, IG_T_READINGS, IG_T_POSITION, IG_T_OPACITY, IG_T_SIZE, IG_T_SHORTCUT, IG_T_HOLD, IG_T_CLOSE};
    ig_text(f, c, IG_FONT_SANS, 20 * u, left, base, word(v, readings ? IG_T_R_FPS + i : names[i]), ig_rgb(here ? 0xffffff : 0xd5dae1, 255));
    if (readings) {
        toggle(c, right, mid, u, shown(v, i));
        return;
    }
    static const char models[IG_MODEL_COUNT][16] = {"LSFG 3.1 Fast", "LSFG 3.1", "LSFG 4"}, targets[IG_TARGET_COUNT][8] = {"2x", "60 fps", "90 fps", "120 fps"};
    char t[32];
    if (i == ROW_FG || i == ROW_HUD) {
        toggle(c, right, mid, u, (int)(i == ROW_FG ? s->fg : s->hud));
    } else if (i == ROW_FG_MODEL) {
        choice(f, c, right, mid, u, base, models[s->fg_model], here);
    } else if (i == ROW_FG_TARGET) {
        choice(f, c, right, mid, u, base, targets[s->fg_target], here);
    } else if (i == ROW_READINGS) {
        uint32_t on = 0;
        for (int k = 0; k < IG_R_COUNT; k++)
            on += (uint32_t)shown(v, k);
        put_num(put_text(put_num(t, on), " / "), IG_R_COUNT);
        ig_symbol(c, IG_SYM_RIGHT, right - 6 * u, mid, 7 * u, 0, ig_rgb(here ? ACCENT : 0x4a525d, 255));
        right_text(f, c, 19 * u, right - 20 * u, base, t, ig_rgb(DIM, 255));
    } else if (i == ROW_POSITION) {
        choice(f, c, right, mid, u, base, word(v, s->position == IG_TOP ? IG_T_TOP : IG_T_BOTTOM), here);
    } else if (i == ROW_OPACITY || i == ROW_SIZE) {
        int opacity = i == ROW_OPACITY;
        put_text(put_num(t, opacity ? s->opacity : s->size), " %");
        choice(f, c, right, mid, u, base, t, here);
        slider(c, right - 124 * u, mid, u, opacity ? s->opacity : s->size, opacity ? IG_OPACITY_MIN : IG_SIZE_MIN, opacity ? IG_OPACITY_MAX : IG_SIZE_MAX);
    } else if (i == ROW_SHORTCUT) {
        choice(f, c, right, mid, u, base, s->shortcut == IG_KEYS_STICKS ? "L3 + R3" : s->shortcut == IG_KEYS_SHOULDERS_STICK ? "L1 + R1 + L3" : "L1 + R1 + Touchpad", here);
    } else if (i == ROW_HOLD) {
        char *p = put_text(put_num(t, s->hold_ms / 1000), ".");
        p = put_num(p, s->hold_ms % 1000 / 100);
        if (s->hold_ms % 100)
            p = put_num(p, s->hold_ms % 100 / 10);
        put_text(p, " s");
        choice(f, c, right, mid, u, base, t, here);
    }
}

static float help(ig_font *f, ig_canvas *c, float x, float mid, float u, int symbol, const char *text)
{
    float r = 7 * u;
    if (symbol == IG_SYM_UP) {
        ig_symbol(c, IG_SYM_UP, x + r, mid - 6 * u, 5.5f * u, 0, ig_rgb(VALUE, 255));
        ig_symbol(c, IG_SYM_DOWN, x + r, mid + 6 * u, 5.5f * u, 0, ig_rgb(VALUE, 255));
    } else if (symbol == IG_SYM_LEFT) {
        ig_symbol(c, IG_SYM_LEFT, x + r - 6 * u, mid, 5.5f * u, 0, ig_rgb(VALUE, 255));
        ig_symbol(c, IG_SYM_RIGHT, x + r + 6 * u, mid, 5.5f * u, 0, ig_rgb(VALUE, 255));
    } else {
        ig_symbol(c, symbol, x + r, mid, symbol == IG_SYM_CROSS ? 5.5f * u : 6.5f * u, 2.4f * u, ig_rgb(symbol == IG_SYM_CROSS ? 0x8fb4f0 : 0xf08f9d, 255));
    }
    return ig_text(f, c, IG_FONT_SANS, 15 * u, x + 2 * r + 8 * u, mid + 5.5f * u, text, ig_rgb(DIM, 255)) + 22 * u;
}

void ig_draw_menu(ig_font *f, ig_canvas *c, const ig_view *v)
{
    float u = (float)c->h / MENU_H;
    int readings = v->menu.page == IG_PAGE_READINGS, rows = readings ? IG_R_COUNT : ROW_COUNT;
    ig_clear(c);
    ig_round(c, 0, 0, (float)c->w, (float)c->h, 22 * u, ig_rgb(0x343a43, 255));
    ig_round(c, 1.5f * u, 1.5f * u, c->w - 3 * u, c->h - 3 * u, 20.5f * u, ig_rgb(SURFACE, 255));
    mark(c, 34 * u, 25 * u, 22 * u);
    ig_text(f, c, IG_FONT_SANS, 23 * u, 78 * u, 44 * u, word(v, readings ? IG_T_READINGS : IG_T_TITLE), ig_rgb(0xffffff, 255));
    ig_rect(c, (int)(16 * u), (int)((MENU_HEAD - 6) * u), c->w - (int)(32 * u), (int)(u + 0.5f), ig_rgb(0x262a31, 255));
    for (int i = 0; i < rows; i++)
        menu_row(f, c, v, i, (MENU_HEAD + MENU_ROW * i) * u, u);
    float mid = (MENU_HEAD + MENU_ROW * MENU_ROWS + MENU_FOOT / 2.0f + 2) * u, x = 34 * u;
    ig_rect(c, (int)(16 * u), (int)((MENU_HEAD + MENU_ROW * MENU_ROWS + 4) * u), c->w - (int)(32 * u), (int)(u + 0.5f), ig_rgb(0x262a31, 255));
    x = help(f, c, x, mid, u, IG_SYM_UP, word(v, IG_T_HELP_MOVE));
    x = help(f, c, x + 4 * u, mid, u, IG_SYM_LEFT, word(v, IG_T_HELP_CHANGE));
    x = help(f, c, x, mid, u, IG_SYM_CROSS, word(v, IG_T_HELP_SELECT));
    help(f, c, x, mid, u, IG_SYM_CIRCLE, word(v, IG_T_HELP_BACK));
}
