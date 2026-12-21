#ifndef PS5T_SMP_H
#define PS5T_SMP_H

#include "smp_ini.h"

#define SMP_ID "shadowmountplus"

void smp_read(smp_config *out);
int smp_is_local(const smp_config *c);
int smp_bind_local(char *err, size_t cap);
void smp_proxy_refresh(void);
int smp_proxy_port(void);
int smp_has_login(void);
int smp_guarded(int port);
int smp_proxy_reserved(int port);

#endif
