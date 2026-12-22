#ifndef PS5T_CHANGES_H
#define PS5T_CHANGES_H

#include "util.h"

typedef enum {
    CH_JOBS,
    CH_CONFIG,
    CH_CLOUD,
    CH_SAVES,
    CH_GAMES,
    CH_PAYLOADS,
    CH_FS,
    CH_PLACES,
    CH_TOOLBOX,
    CH_REMOTE,
    CH_GITHUB,
    CH_AUTH,
    CH_INGAME,
    CH_COUNT
} ch_topic;

#define CHANGES_WAIT_MS 25000
#define CHANGES_MAX_WAITERS 12

void changes_bump(ch_topic t);
void changes_bump_quiet(ch_topic t);
void changes_job_done(const char *type);
uint64_t changes_seq(void);
const char *changes_boot(void);
int changes_enter(void);
void changes_leave(void);
int changes_wait(uint64_t since, int64_t ms, int fd);
void changes_topics_json(sbuf *b, uint64_t since, int *jobs_moved);
int changes_watched(void);
int changes_sample_wait(int64_t ms);
void changes_stop(void);

#endif
