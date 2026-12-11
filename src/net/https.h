#ifndef PS5T_HTTPS_H
#define PS5T_HTTPS_H

#include <stdio.h>
#include "../core/util.h"

typedef struct {
    const char *method;
    const char *url;
    const char *const *headers;
    const void *body;
    size_t body_len;
    FILE *sink;
    size_t max_body;
    int follow;
    volatile int *cancel;
    long timeout_s;
    void (*progress)(void *ctx, int64_t done, int64_t total);
    void *progress_ctx;
} https_req;

typedef struct {
    int status;
    sbuf body;
    sbuf headers;
} https_resp;

int https_init(void);
void https_term(void);
int https_do(const https_req *rq, https_resp *rs);
void https_resp_init(https_resp *rs);
void https_resp_free(https_resp *rs);
int https_header(const https_resp *rs, const char *name, char *out, size_t cap);
int64_t https_range_end(const https_resp *rs);
int https_post_form(const char *url, const char *form, https_resp *rs);

#endif
