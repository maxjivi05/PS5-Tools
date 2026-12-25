#ifndef PS5T_DEBUGLOG_H
#define PS5T_DEBUGLOG_H

#include "../net/httpd.h"

#define DEBUG_LOGS_KEPT 5

void debuglog_stop(void);
void debuglog_apply(void);
void debuglog_json(sbuf *out);
int debuglog_clear(void);
void h_debug_export(http_ctx *c);

#endif
