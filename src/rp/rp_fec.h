#ifndef PS5T_RP_FEC_H
#define PS5T_RP_FEC_H

#include <stddef.h>
#include <stdint.h>

#define RP_FEC_MAX_UNITS 256

int rp_fec_encode(const uint8_t *const *src, uint8_t *const *parity, int k, int m, size_t unit_size);
int rp_fec_decode(uint8_t *const *units, const int *present, int k, int m, size_t unit_size);

#endif
