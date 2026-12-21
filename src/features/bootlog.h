#ifndef PS5T_BOOTLOG_H
#define PS5T_BOOTLOG_H

#include <stdint.h>

typedef enum { BOOTLOG_UNKNOWN, BOOTLOG_RUNNING, BOOTLOG_CLEAN, BOOTLOG_CRASH } bootlog_verdict;

bootlog_verdict bootlog_after(const char *log, int64_t at);
int bootlog_short_boots(const char *log, int64_t boot, int64_t seen, int64_t max_s);

#endif
