#ifndef PS5T_DISCFIX_H
#define PS5T_DISCFIX_H

#include "../core/util.h"

int discfix_available(void);

int discfix_netinfo(const char *ps5_ip, sbuf *out, char *err, size_t cap);

int discfix_run_submit(const char *ps5_ip, const char *mac, const char *fw);

#endif
