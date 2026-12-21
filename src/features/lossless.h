#ifndef PS5T_LOSSLESS_H
#define PS5T_LOSSLESS_H

#include "../core/util.h"
#include "../net/httpd.h"

#define LOSSLESS_DIR "/data/ps5-tools/lossless"
#define LOSSLESS_PACK_DIR "/data/ps5-fg-ng"
#define LOSSLESS_PACK LOSSLESS_PACK_DIR "/lsfg4.ngp"

void lossless_init(void);
const char *lossless_blocked(void);
void h_lossless_get(http_ctx *c);
void h_lossless_put(http_ctx *c);
void h_lossless_import(http_ctx *c);
void h_lossless_delete(http_ctx *c);

#endif
