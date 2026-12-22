#ifndef PS5T_KRAKEN_H
#define PS5T_KRAKEN_H

#include "smp_ini.h"

#define KRAKEN_ID "kraken-mount"
#define KRAKEN_PORT 8097

void kraken_parse(const char *text, smp_config *out);
void kraken_read(smp_config *out);

#endif
