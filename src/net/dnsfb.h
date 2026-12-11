#ifndef PS5T_DNSFB_H
#define PS5T_DNSFB_H

#include <stddef.h>
#include <stdint.h>

size_t dns_build_query(const char *host, uint16_t id, unsigned char *out, size_t cap);
int dns_parse_a(const unsigned char *msg, size_t len, uint16_t id, char *ip, size_t cap);
int dns_public_a(const char *host, char *ip, size_t cap);
int dns_is_ip(const char *host);

#endif
