#ifndef PS5T_I18N_H
#define PS5T_I18N_H

#include "config.h"

#include <stddef.h>

typedef struct {
    const char *name;
    const char *value;
} i18n_arg;

void i18n_text(const char *key, char *out, size_t cap);
void i18n_format(const char *key, const i18n_arg *args, int nargs, char *out, size_t cap);
void note_send(note_kind kind, const char *msg);
void i18n_notify(note_kind kind, const char *key, const i18n_arg *args, int nargs);

#endif
