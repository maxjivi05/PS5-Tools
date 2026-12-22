#ifndef PS5T_HTTPD_H
#define PS5T_HTTPD_H

#include "../core/util.h"

typedef struct {
    int fd;
    char method[8];
    char path[512];
    char query[1024];
    char *body;
    size_t body_len;
    int has_csrf_header;
    char accept_language[64];
    char session[80];
    char range[64];
    size_t content_length;
    int has_length;
    int chunked;
    char host[256];
    char user_agent[256];
    char content_type[96];
    char origin[272];
    char peer[48];
    const char *pre;
    size_t pre_len;
    size_t consumed;
    int status;
    int send_failed;
} http_ctx;

typedef void (*http_handler)(http_ctx *c);

typedef struct {
    const char *method;
    const char *path;
    http_handler fn;
} http_route;

typedef struct {
    const char *path;
    const char *mime;
    const unsigned char *data;
    unsigned len;
} http_asset;

#define HTTP_BODY_CUT -1

typedef int (*http_guard)(http_ctx *c);

void httpd_set_streams(const http_route *routes, int n);
void httpd_set_guard(http_guard g);
long http_read_body(http_ctx *c, void *buf, size_t cap);
int http_save_body(http_ctx *c, const char *path, mode_t mode);
int http_send_head(http_ctx *c, int status, const char *mime, long long len, const char *extra_headers);
int http_write(http_ctx *c, const void *data, size_t len);
int httpd_start(int port, const http_route *routes, int nroutes, const http_asset *assets, int nassets);
int httpd_start_local(int port, const http_route *routes, int nroutes, const http_asset *assets, int nassets);
void httpd_stop(void);
int httpd_start_proxy(int port, http_handler fn);
int http_tunnel(http_ctx *c, int upstream);
void http_send(http_ctx *c, int status, const char *mime, const void *data, size_t len, const char *extra_headers);
void http_json(http_ctx *c, int status, const sbuf *body);
void http_error(http_ctx *c, int status, const char *key);
int http_query(const http_ctx *c, const char *key, char *out, size_t cap);

#endif
