#ifndef PS5T_SMP_INI_H
#define PS5T_SMP_INI_H

#include "../core/util.h"

#define SMP_DEFAULT_PORT 10101
#define SMP_LOCAL "127.0.0.1"

typedef enum { SMP_MISSING, SMP_READY, SMP_LEGACY, SMP_BROKEN } smp_state;

typedef struct {
    smp_state state;
    char bind[16];
    int port;
    int enabled;
    int fakelib;
} smp_config;

void smp_ini_defaults(smp_config *c, smp_state state);
void smp_ini_parse(const char *text, smp_config *out);
void smp_ini_bind_local(const char *text, sbuf *out);

#endif
