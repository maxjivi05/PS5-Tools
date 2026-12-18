#ifndef PS5T_API_H
#define PS5T_API_H

#include "net/httpd.h"

const http_route *api_routes(int *n);
const http_route *api_streams(int *n);
int api_guard(http_ctx *c);
void api_set_ready(void);
int api_power_action(void);
int api_restart_self(void);

#endif
