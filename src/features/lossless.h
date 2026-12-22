#ifndef PS5T_LOSSLESS_H
#define PS5T_LOSSLESS_H

#include "../core/util.h"
#include "../net/httpd.h"

#define LOSSLESS_DIR "/data/ps5-tools/lossless"
#define LOSSLESS_PACK_DIR "/data/ps5-fg-ng"
#define LOSSLESS_PACK LOSSLESS_PACK_DIR "/lsfg4.ngp"
#define LOSSLESS_PACK_W 3840
#define LOSSLESS_PACK_H 2160

void lossless_init(void);
const char *lossless_blocked(void);
unsigned lossless_models(void);
const char *lossless_source(int model, char sha[65]);
int lossless_pack_sha(char sha[65]);
const char *lossless_take_pack(const char *tmp, unsigned order, char sha[65]);
const char *lossless_take_size(const char *tmp, const char *model, int width, int height);
void h_lossless_get(http_ctx *c);
void h_lossless_put(http_ctx *c);
void h_lossless_import(http_ctx *c);
void h_lossless_delete(http_ctx *c);

#endif
