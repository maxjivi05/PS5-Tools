#ifndef PS5T_MOVES_H
#define PS5T_MOVES_H

#include "../net/httpd.h"

#define MOVE_NONE 0
#define MOVE_PACKAGE 1
#define MOVE_FOLDER 2
#define MOVE_IMAGE 3

int moves_kind(const char *title, const char *app, char *source, size_t cap);
const char *moves_kind_name(int kind);
void h_pc_hello(http_ctx *c);
void h_pc_poll(http_ctx *c);
void h_pc_report(http_ctx *c);
void h_pc_list(http_ctx *c);
void h_move_store(http_ctx *c);
void h_move_fetch(http_ctx *c);
void moves_stop(void);

#endif
