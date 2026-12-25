#ifndef PS5T_LOG_H
#define PS5T_LOG_H

#include "util.h"

void log_init(const char *path);
void log_set_sink(void (*sink)(const char *line));
void log_msg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void log_dump_json(sbuf *out);

#endif
