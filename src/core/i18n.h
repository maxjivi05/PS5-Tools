#ifndef PS5T_I18N_H
#define PS5T_I18N_H

#include <stddef.h>

typedef struct {
    const char *name;
    const char *value;
} i18n_arg;

void i18n_text(const char *key, char *out, size_t cap);
void i18n_format(const char *key, const i18n_arg *args, int nargs, char *out, size_t cap);
void i18n_notify(const char *key, const i18n_arg *args, int nargs);

#endif
