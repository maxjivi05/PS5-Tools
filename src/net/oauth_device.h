#ifndef PS5T_OAUTH_DEVICE_H
#define PS5T_OAUTH_DEVICE_H

#include <stddef.h>
#include <pthread.h>
#include <stdint.h>
#include "../core/json.h"
#include "../core/jobs.h"

typedef struct {
    char device_code[512];
    char user_code[64];
    char verification_url[256];
    int interval;
    int expires_in;
} cloud_link_info;

typedef enum { LINK_DONE = 0, LINK_PENDING = 1, LINK_SLOW_DOWN = 2, LINK_FAILED = -1 } link_result;

typedef struct {
    pthread_mutex_t lock;
    cloud_link_info info;
    int64_t expires;
    int active;
} link_state;

#define LINK_STATE_INIT {.lock = PTHREAD_MUTEX_INITIALIZER}

typedef int (*link_begin_fn)(cloud_link_info *info, char *err, size_t cap);
typedef link_result (*link_poll_fn)(const cloud_link_info *info, char *err, size_t cap);

int oauth_device_run(job *j, link_state *st, link_begin_fn begin, link_poll_fn poll, char *err, size_t cap);
void link_state_json(link_state *st, sbuf *b);
void oauth_map_error(const char *e, char *err, size_t cap);
int oauth_device_begin(const char *url, const char *form, const char *default_verify, cloud_link_info *info,
                       char *err, size_t cap);
link_result oauth_device_poll(const char *url, const char *form, jval **token, char *err, size_t cap);

#endif
