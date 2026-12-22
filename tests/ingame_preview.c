#include "../src/ingame/ig_ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static ig_font g_font;

static uint32_t backdrop(int x, int y, int w, int h)
{
    int r = 28 + 90 * y / h + (x * 60 / w), g = 60 + 70 * y / h, b = 96 + 60 * (w - x) / w;
    int hill = h * 6 / 10 + (int)((x % (w / 4)) * (w / 4 - x % (w / 4)) / (w / 3));
    if (y > hill) {
        r = 34 + (x * 31 / w);
        g = 74 - 30 * (y - hill) / h;
        b = 40;
    }
    return (uint32_t)(r | g << 8 | b << 16) | 0xff000000u;
}

static void place(uint32_t *screen, int sw, const ig_canvas *c, int ox, int oy)
{
    for (int y = 0; y < c->h; y++)
        for (int x = 0; x < c->w; x++) {
            uint32_t s = c->px[y * c->w + x], *d = &screen[(oy + y) * sw + ox + x], out = 0xff000000u, a = 255 - (s >> 24);
            for (int k = 0; k < 24; k += 8)
                out |= (((s >> k) & 255) + (((*d >> k) & 255) * a + 127) / 255) << k;
            *d = out;
        }
}

int main(int argc, char **argv)
{
    if (argc != 9)
        return 2;
    int w = atoi(argv[2]), h = atoi(argv[3]);
    ig_view v = {.sensors = {47, 63, 58, 2230, 168, 34}, .fps_x10 = 300, .shown_x10 = 599, .low1_x10 = 288, .free_mb = 412, .language = (uint32_t)atoi(argv[4])};
    ig_settings_defaults(&v.settings);
    v.settings.readings = (uint32_t)strtoul(argv[5], NULL, 0);
    v.settings.size = (uint32_t)atoi(argv[6]);
    v.settings.position = (uint32_t)atoi(argv[7]);
    int page = atoi(argv[8]);
    for (int i = 0; i < IG_GRAPH_FRAMES; i++)
        v.graph[i] = (uint16_t)(167 + (i * 37 % 11) - 5 + (i % 71 == 30 ? 150 : 0) + (i > 140 && i < 152 ? 60 : 0));
    uint32_t *screen = malloc((size_t)w * h * 4);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            screen[y * w + x] = backdrop(x, y, w, h);
    uint32_t bw, bh;
    ig_strip_box((uint32_t)w, (uint32_t)h, v.settings.size, &bw, &bh);
    ig_canvas c = {calloc((size_t)bw * bh, 4), (int)bw, (int)bh, 0, (int)bh};
    ig_draw_strip(&g_font, &c, &v, (uint32_t)h);
    place(screen, w, &c, 0, v.settings.position == IG_TOP ? 0 : h - (int)bh);
    free(c.px);
    if (page >= 0) {
        v.menu.page = (uint32_t)page;
        v.menu.row = page ? 3 : 3;
        ig_menu_box((uint32_t)h, &bw, &bh);
        c = (ig_canvas){calloc((size_t)bw * bh, 4), (int)bw, (int)bh, 0, (int)bh};
        ig_draw_menu(&g_font, &c, &v);
        place(screen, w, &c, 64 * h / 1080, (h - (int)bh) / 2);
        free(c.px);
    }
    FILE *f = fopen(argv[1], "wb");
    if (!f)
        return 1;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        unsigned char p[3] = {(unsigned char)screen[i], (unsigned char)(screen[i] >> 8), (unsigned char)(screen[i] >> 16)};
        fwrite(p, 1, 3, f);
    }
    fclose(f);
    free(screen);
    return 0;
}
