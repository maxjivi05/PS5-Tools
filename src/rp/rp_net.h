#ifndef PS5T_RP_NET_H
#define PS5T_RP_NET_H

#include <stddef.h>

int rp_random(void *buf, size_t n);
void rp_sleep_ms(int ms);
int rp_udp_exchange(const char *host, int port, int local_port, const void *data, size_t n, void *out, size_t cap, int timeout_ms);
int rp_udp_send(const char *host, int port, const void *data, size_t n);
int rp_tcp_exchange(const char *host, int port, const void *data, size_t n, void *out, size_t cap, int timeout_ms);

#endif
