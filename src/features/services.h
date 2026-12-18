#ifndef PS5T_SERVICES_H
#define PS5T_SERVICES_H

#include "../core/util.h"

#define SERVICES_MAX 32

typedef struct {
    char id[32];
    char name[64];
    int port;
    char path[64];
    int available;
} svc_web;

void services_start(void);
void services_stop(void);
void services_launched(const char *id, const char *name);
void services_wanted(void);
int services_web(svc_web *out, int max);
int services_tunnel_allowed(int port);

#endif
