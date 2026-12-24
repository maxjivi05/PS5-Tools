#ifndef PS5T_DISCFIX_H
#define PS5T_DISCFIX_H

#include "../core/util.h"

/* Offline PS5 disc-drive pairing fix. Host build only: it runs the bundled
 * Blu-Point exploit against the console and delivers the ps5-ddd-bypass
 * payload. On the console build every call reports "not available". */

/* 1 when the feature can run here (host build and the bundled tool is found). */
int discfix_available(void);

/* Write recommended manual-IP values (JSON) for the given PS5 IPv4 to out.
 * Returns 0 on success, -1 on failure (err holds an i18n key). */
int discfix_netinfo(const char *ps5_ip, sbuf *out, char *err, size_t cap);

/* Start the fix job (power-cycle driven by the UI). Returns a job id,
 * -2 for a bad argument, -1 when busy or unavailable. */
int discfix_run_submit(const char *ps5_ip, const char *mac, const char *fw);

#endif
