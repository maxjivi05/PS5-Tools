#ifndef PS5T_DESTS_H
#define PS5T_DESTS_H

#include "cloud.h"
#include "../core/json.h"
#include "../core/util.h"

int dests_load(cloud_dest *out, int max, int with_password);
int dests_get(const char *id, cloud_dest *out, int with_password);
int dests_enabled(cloud_dest *out, int max);
int dests_replace(const jval *arr, char *err, size_t cap);
int dests_use_gdrive(void);
int dests_from_json(const jval *o, cloud_dest *out, char *err, size_t cap);
void dests_json(sbuf *b);
int dests_path_ok(const char *path);

#endif
