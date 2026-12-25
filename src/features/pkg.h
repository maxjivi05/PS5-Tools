#ifndef PS5T_PKG_H
#define PS5T_PKG_H

#include "../core/jobs.h"
#include "../net/httpd.h"

#define PKG_FILE_PREFIX "/api/pkg/file/"

void h_pkg_open(http_ctx *c);
void h_pkg_info(http_ctx *c);
void h_pkg_icon(http_ctx *c);
void h_pkg_want(http_ctx *c);
void h_pkg_give(http_ctx *c);
void h_pkg_install(http_ctx *c);
void h_pkg_close(http_ctx *c);
void h_pkg_file(http_ctx *c);
void pkg_stop(void);

typedef struct pkg_session pkg_session;

pkg_session *pkg_relay_open(const char *name, int64_t size);
int pkg_relay_id(const pkg_session *s);
int pkg_relay_read(pkg_session *s, int64_t off, void *out, size_t len);
int64_t pkg_relay_quiet_ms(pkg_session *s);
const char *pkg_relay_install(job *j, pkg_session *s, int64_t before, int64_t total);
void pkg_relay_close(pkg_session *s);


#endif
