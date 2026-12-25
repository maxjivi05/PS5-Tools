#ifndef PS5T_PKG_H
#define PS5T_PKG_H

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

#endif
