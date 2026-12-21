#ifndef PS5T_FRAMEGEN_H
#define PS5T_FRAMEGEN_H

#include "../core/jobs.h"
#include "../core/util.h"
#include "../platform/platform.h"

#define FRAMEGEN_OPTIONS_MAX 8

typedef struct framegen_provider framegen_provider;

typedef struct {
    const framegen_provider *provider;
    const char *id;
    const char *name;
    const char *author;
    const char *url;
    const char *release;
    const char *const *versions;
    const char *const *needs;
    int base;
    int pro;
    int lossless;
    int preferred;
} framegen_option;

struct framegen_provider {
    const char *id;
    int (*options)(const char *title, framegen_option *out, int max);
    int (*active)(const plat_proc *procs, int n, char *id, size_t cap);
    int (*installed)(const char *id, char *version, size_t cap);
    int (*start)(const framegen_option *o, job *j, char *err, size_t cap);
    int (*stop_submit)(const char *id);
};

int framegen_preflight(const char *title, const char *id, char *err, size_t cap);
int framegen_json(const char *title, sbuf *out);
int framegen_start_submit(const char *title, const char *id);
int framegen_stop_submit(const char *title, const char *id);

#endif
