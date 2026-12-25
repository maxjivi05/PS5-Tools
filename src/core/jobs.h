#ifndef PS5T_JOBS_H
#define PS5T_JOBS_H

#include "util.h"

#define JOB_LANES 4
#define JOB_SLOTS 32
#define LANE_CLOUD 0
#define LANE_LOCAL 1
#define LANE_LINK 2
#define LANE_MOVE 3

typedef struct job job;

typedef int (*job_fn)(job *j, void *arg, sbuf *result, char *err_key, size_t err_cap);

typedef enum { JS_FREE, JS_QUEUED, JS_RUNNING, JS_DONE, JS_FAILED, JS_CANCELLED } job_state;

typedef struct {
    int id;
    job_state state;
    char type[32];
    char msg_key[64];
    char detail[160];
    char err_key[64];
    int pct;
    int64_t done;
    int64_t total;
    int64_t rate;
} job_view;

int jobs_start(void);
void jobs_stop(void);
int jobs_submit(const char *type, int lane, job_fn fn, void *arg, void (*free_arg)(void *));
int jobs_submit_key(const char *type, const char *key, int lane, job_fn fn, void *arg, void (*free_arg)(void *));
int jobs_cancel(int id);
int jobs_active(const char *type);
int jobs_view(job_view *out, int max);
void jobs_to_json(sbuf *out, int only_id);

void job_progress(job *j, int pct, const char *msg_key, const char *detail);
void job_transfer(job *j, int64_t done, int64_t total, int64_t rate);
int job_cancelled(const job *j);
volatile int *job_cancel_flag(job *j);
int job_id(const job *j);

#endif
