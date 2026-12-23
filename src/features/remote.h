#ifndef PS5T_REMOTE_H
#define PS5T_REMOTE_H

#include "../core/util.h"
#include "../platform/platform.h"

void remote_reload(void);
void remote_refresh(void);
void remote_stop(void);
int remote_woke(void);
int remote_logout(void);
int remote_reauth(void);
int remote_orbit_available(void);
void remote_status_json(sbuf *b);
void remote_state_json(sbuf *b);
void remote_discover_json(sbuf *b, const char *version);

#endif
