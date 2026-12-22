#ifndef PS5T_IG_UI_H
#define PS5T_IG_UI_H

#include "ig_abi.h"
#include "ig_draw.h"
#include "ig_stats.h"

enum { IG_PAGE_MAIN, IG_PAGE_READINGS };

typedef struct {
    uint32_t page;
    uint32_t row;
} ig_menu;

typedef struct {
    ig_settings settings;
    ig_sensors sensors;
    uint32_t fps_x10;
    uint32_t low1_x10;
    uint32_t shown_x10;
    int32_t free_mb;
    uint32_t language;
    ig_menu menu;
    uint16_t graph[IG_GRAPH_FRAMES];
    uint32_t graph_head;
} ig_view;

#define IG_MENU_CHANGED 1u
#define IG_MENU_MOVED 2u
#define IG_MENU_CLOSE 4u

uint32_t ig_menu_key(ig_menu *m, ig_settings *s, uint32_t keys);
void ig_strip_box(uint32_t screen_w, uint32_t screen_h, uint32_t size, uint32_t *w, uint32_t *h);
void ig_menu_box(uint32_t screen_h, uint32_t *w, uint32_t *h);
void ig_draw_strip(ig_font *f, ig_canvas *c, const ig_view *v, uint32_t screen_h);
void ig_draw_menu(ig_font *f, ig_canvas *c, const ig_view *v);

#endif
