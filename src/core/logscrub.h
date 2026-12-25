#ifndef PS5T_LOGSCRUB_H
#define PS5T_LOGSCRUB_H

#include "util.h"

void scrub_text(sbuf *out, const char *s, size_t n, const char *const *names, int nnames);

#endif
