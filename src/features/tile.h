#ifndef PS5T_TILE_H
#define PS5T_TILE_H

#include "../core/util.h"
#include "../net/httpd.h"

#define TILE_BUSY (-3)

void tile_status_json(sbuf *out);
int tile_install_submit(void);
int tile_remove_submit(void);
const http_route *tile_launcher_routes(int *n);
int tile_launcher_firmware(const char *user_agent, char *out, size_t cap);
void tile_launcher_manifest(const char *manifest, size_t len, const char *fw, sbuf *out);

extern const http_asset g_launcher[];
extern const int g_launcher_count;

#endif
