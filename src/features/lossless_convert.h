#ifndef PS5T_LOSSLESS_CONVERT_H
#define PS5T_LOSSLESS_CONVERT_H

#include "../core/util.h"

#define LSFG_HELPER_ELF "lsfg-convert.elf"
#define LSFG_HELPER_URL "https://github.com/maxjivi05/lsfg-convert/releases/download/v1.0.0/" LSFG_HELPER_ELF
#define LSFG_HELPER_SHA256 "c9c47b1b933d40d18bb2e2a5c0088e13b4693c1c33ca7f8f729d25dfdd368f22"
#define LSFG_HELPER_BYTES 13214136u
#define LSFG_LIMIT_S 90

enum { LSFG_31_FAST, LSFG_31, LSFG_4, LSFG_MODELS };

void lossless_convert_load(void);
void lossless_convert_start(void);
void lossless_convert_stop(void);
void lossless_convert_imported(unsigned models);
void lossless_convert_forget(int files);
int lossless_convert_submit(const char *model, int flow);
int lossless_convert_can(const char *model);
int lossless_convert_size(const char *model, int width, int height);
int lossless_convert_wanted(unsigned order);
const char *lossless_convert_reason(void);
void lossless_convert_json(sbuf *b, unsigned models, const char *pack_sha);

#endif
