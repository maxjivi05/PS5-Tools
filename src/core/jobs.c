#include "jobs.h"
#include "changes.h"
#include "log.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

struct job {
    int id;
    job_state state;
    char type[32];
    char key[256];
    int nodedup;
    int lane;
    int pct;
    char msg_key[64];
    char detail[160];
    char err_key[64];
    char *result;
    volatile int cancel;
    int64_t created;
    int64_t finished;
    int64_t bumped_ms;
    int64_t done;
    int64_t total;
    int64_t rate;
    job_fn fn;
    void *arg;
    void (*free_arg)(void *);
};

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cond = PTHREAD_COND_INITIALIZER;
static job g_jobs[JOB_SLOTS];
static int g_next_id = 1;
static int g_stop;
static pthread_t g_workers[JOB_LANES];
static int g_started;
static int g_exited[JOB_LANES];
static pthread_cond_t g_exit_cond;
static int g_exit_cond_ok;

#define JOBS_STOP_WAIT_MS 15000
#define JOBS_PROGRESS_MS 200

static job *find_slot(void)
{
    job *oldest = NULL;
    for (int i = 0; i < JOB_SLOTS; i++) {
        job *j = &g_jobs[i];
        if (j->state == JS_FREE)
            return j;
        if (j->state == JS_DONE || j->state == JS_FAILED || j->state == JS_CANCELLED)
            if (!oldest || j->id < oldest->id)
                oldest = j;
    }
    return oldest;
}

static job *next_queued(int lane)
{
    job *best = NULL;
    for (int i = 0; i < JOB_SLOTS; i++)
        if (g_jobs[i].state == JS_QUEUED && g_jobs[i].lane == lane && (!best || g_jobs[i].id < best->id))
            best = &g_jobs[i];
    return best;
}

static void *worker(void *arg)
{
    int lane = (int)(intptr_t)arg;
    pthread_mutex_lock(&g_lock);
    while (!g_stop) {
        job *j = next_queued(lane);
        if (!j) {
            pthread_cond_wait(&g_cond, &g_lock);
            continue;
        }
        j->state = j->cancel ? JS_CANCELLED : JS_RUNNING;
        changes_bump_quiet(CH_JOBS);
        if (j->state == JS_CANCELLED) {
            if (j->free_arg)
                j->free_arg(j->arg);
            j->arg = NULL;
            continue;
        }
        job_fn fn = j->fn;
        void *a = j->arg;
        pthread_mutex_unlock(&g_lock);
        sbuf res;
        sb_init(&res);
        char err[64] = "";
        int rc = fn(j, a, &res, err, sizeof(err));
        pthread_mutex_lock(&g_lock);
        if (j->free_arg)
            j->free_arg(a);
        j->arg = NULL;
        free(j->result);
        j->result = res.len ? sb_steal(&res) : NULL;
        sb_free(&res);
        j->finished = now_unix();
        if (rc == 0)
            j->state = JS_DONE;
        else if (j->cancel)
            j->state = JS_CANCELLED;
        else
            j->state = JS_FAILED;
        if (j->state == JS_DONE)
            j->pct = 100;
        str_copy(j->err_key, sizeof(j->err_key), rc == 0 ? "" : (err[0] ? err : "error.unknown"));
        if (rc != 0 && !j->cancel)
            log_msg("job %d (%s) failed: %s", j->id, j->type, j->err_key);
        changes_bump(CH_JOBS);
        changes_job_done(j->type);
    }
    g_exited[lane] = 1;
    if (g_exit_cond_ok)
        pthread_cond_broadcast(&g_exit_cond);
    pthread_mutex_unlock(&g_lock);
    return NULL;
}

int jobs_start(void)
{
    pthread_mutex_lock(&g_lock);
    g_stop = 0;
    int rc = 0;
    if (!g_started) {
        if (!g_exit_cond_ok)
            g_exit_cond_ok = cond_init_mono(&g_exit_cond) == 0;
        int n = 0;
        for (; n < JOB_LANES && rc == 0; n++) {
            g_exited[n] = 0;
            rc = thread_spawn(&g_workers[n], 1024 * 1024, worker, (void *)(intptr_t)n);
        }
        g_started = rc == 0 ? JOB_LANES : n - 1;
    }
    pthread_mutex_unlock(&g_lock);
    return rc;
}

void jobs_stop(void)
{
    pthread_mutex_lock(&g_lock);
    g_stop = 1;
    for (int i = 0; i < JOB_SLOTS; i++)
        g_jobs[i].cancel = 1;
    pthread_cond_broadcast(&g_cond);
    int started = g_started;
    g_started = 0;
    int64_t until = now_mono_ms() + JOBS_STOP_WAIT_MS;
    for (;;) {
        int left = 0;
        for (int i = 0; i < started; i++)
            left += !g_exited[i];
        int64_t ms = until - now_mono_ms();
        if (!left || ms <= 0)
            break;
        if (g_exit_cond_ok) {
            cond_wait_ms(&g_exit_cond, &g_lock, ms);
        } else {
            pthread_mutex_unlock(&g_lock);
            sleep_ms(100);
            pthread_mutex_lock(&g_lock);
        }
    }
    int exited[JOB_LANES];
    for (int i = 0; i < started; i++)
        exited[i] = g_exited[i];
    pthread_mutex_unlock(&g_lock);
    for (int i = 0; i < started; i++) {
        if (exited[i]) {
            pthread_join(g_workers[i], NULL);
        } else {
            log_msg("jobs: lane %d still busy after %d s, not waiting", i, JOBS_STOP_WAIT_MS / 1000);
            pthread_detach(g_workers[i]);
        }
    }
}

int jobs_submit(const char *type, int lane, job_fn fn, void *arg, void (*free_arg)(void *))
{
    return jobs_submit_key(type, "", lane, fn, arg, free_arg);
}

int jobs_submit_key(const char *type, const char *key, int lane, job_fn fn, void *arg, void (*free_arg)(void *))
{
    pthread_mutex_lock(&g_lock);
    for (int i = 0; key && i < JOB_SLOTS; i++) {
        job *j = &g_jobs[i];
        if ((j->state == JS_QUEUED || j->state == JS_RUNNING) && !j->nodedup && !j->cancel && strcmp(j->type, type) == 0 &&
            strcmp(j->key, key) == 0) {
            int id = j->id;
            pthread_mutex_unlock(&g_lock);
            if (free_arg)
                free_arg(arg);
            return id;
        }
    }
    job *j = find_slot();
    if (!j) {
        pthread_mutex_unlock(&g_lock);
        if (free_arg)
            free_arg(arg);
        return -1;
    }
    free(j->result);
    memset(j, 0, sizeof(*j));
    j->id = g_next_id++;
    j->state = JS_QUEUED;
    str_copy(j->type, sizeof(j->type), type);
    str_copy(j->key, sizeof(j->key), key ? key : "");
    j->nodedup = key == NULL;
    j->lane = lane >= 0 && lane < JOB_LANES ? lane : 0;
    str_copy(j->msg_key, sizeof(j->msg_key), "job.queued");
    j->created = now_unix();
    j->fn = fn;
    j->arg = arg;
    j->free_arg = free_arg;
    int id = j->id;
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);
    changes_bump_quiet(CH_JOBS);
    return id;
}

int jobs_cancel(int id)
{
    int rc = -1;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < JOB_SLOTS; i++) {
        job *j = &g_jobs[i];
        if (j->id == id && (j->state == JS_QUEUED || j->state == JS_RUNNING)) {
            j->cancel = 1;
            if (j->state == JS_QUEUED) {
                j->state = JS_CANCELLED;
                if (j->free_arg)
                    j->free_arg(j->arg);
                j->arg = NULL;
            }
            rc = 0;
        }
    }
    pthread_mutex_unlock(&g_lock);
    if (rc == 0)
        changes_bump_quiet(CH_JOBS);
    return rc;
}

int jobs_active(const char *type)
{
    int id = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < JOB_SLOTS; i++) {
        job *j = &g_jobs[i];
        if ((j->state == JS_QUEUED || j->state == JS_RUNNING) && (!type || strcmp(j->type, type) == 0))
            id = j->id;
    }
    pthread_mutex_unlock(&g_lock);
    return id;
}

int jobs_view(job_view *out, int max)
{
    int n = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < JOB_SLOTS && n < max; i++) {
        const job *j = &g_jobs[i];
        if (j->state == JS_FREE)
            continue;
        job_view *v = &out[n++];
        v->id = j->id;
        v->state = j->state;
        str_copy(v->type, sizeof(v->type), j->type);
        str_copy(v->msg_key, sizeof(v->msg_key), j->msg_key);
        str_copy(v->detail, sizeof(v->detail), j->detail);
        str_copy(v->err_key, sizeof(v->err_key), j->err_key);
        v->pct = j->pct;
        v->done = j->done;
        v->total = j->total;
        v->rate = j->rate;
    }
    pthread_mutex_unlock(&g_lock);
    return n;
}

static const char *state_name(job_state s)
{
    switch (s) {
    case JS_QUEUED: return "queued";
    case JS_RUNNING: return "running";
    case JS_DONE: return "done";
    case JS_FAILED: return "failed";
    case JS_CANCELLED: return "cancelled";
    default: return "free";
    }
}

static void job_json(sbuf *b, const job *j, int full)
{
    sb_printf(b, "{\"id\":%d,\"type\":", j->id);
    sb_json_str(b, j->type);
    sb_printf(b, ",\"state\":\"%s\",\"pct\":%d,\"msg\":", state_name(j->state), j->pct);
    sb_json_str(b, j->msg_key);
    sb_puts(b, ",\"detail\":");
    sb_json_str(b, j->detail);
    sb_puts(b, ",\"error\":");
    sb_json_str(b, j->err_key);
    sb_printf(b, ",\"created\":%lld,\"finished\":%lld", (long long)j->created, (long long)j->finished);
    if (j->total > 0)
        sb_printf(b, ",\"done\":%lld,\"total\":%lld,\"rate\":%lld", (long long)j->done, (long long)j->total, (long long)j->rate);
    if (full) {
        sb_puts(b, ",\"result\":");
        sb_puts(b, j->result ? j->result : "null");
    }
    sb_putc(b, '}');
}

void jobs_to_json(sbuf *out, int only_id)
{
    pthread_mutex_lock(&g_lock);
    if (only_id) {
        int found = 0;
        for (int i = 0; i < JOB_SLOTS; i++)
            if (g_jobs[i].state != JS_FREE && g_jobs[i].id == only_id) {
                job_json(out, &g_jobs[i], 1);
                found = 1;
            }
        if (!found)
            sb_puts(out, "null");
    } else {
        sb_putc(out, '[');
        int first = 1;
        for (int id = g_next_id - 1; id > 0 && id >= g_next_id - JOB_SLOTS; id--) {
            for (int i = 0; i < JOB_SLOTS; i++) {
                if (g_jobs[i].state != JS_FREE && g_jobs[i].id == id) {
                    if (!first)
                        sb_putc(out, ',');
                    first = 0;
                    job_json(out, &g_jobs[i], 0);
                }
            }
        }
        sb_putc(out, ']');
    }
    pthread_mutex_unlock(&g_lock);
}

void job_progress(job *j, int pct, const char *msg_key, const char *detail)
{
    if (!j)
        return;
    pthread_mutex_lock(&g_lock);
    if (pct >= 0)
        j->pct = pct > 100 ? 100 : pct;
    if (msg_key)
        str_copy(j->msg_key, sizeof(j->msg_key), msg_key);
    if (detail)
        str_copy(j->detail, sizeof(j->detail), detail);
    int64_t now = now_mono_ms();
    int due = now - j->bumped_ms >= JOBS_PROGRESS_MS;
    if (due)
        j->bumped_ms = now;
    pthread_mutex_unlock(&g_lock);
    if (due)
        changes_bump_quiet(CH_JOBS);
}

void job_transfer(job *j, int64_t done, int64_t total, int64_t rate)
{
    if (!j)
        return;
    pthread_mutex_lock(&g_lock);
    j->done = done;
    j->total = total;
    j->rate = rate;
    pthread_mutex_unlock(&g_lock);
}

int job_cancelled(const job *j)
{
    return j ? j->cancel : 0;
}

volatile int *job_cancel_flag(job *j)
{
    return j ? &j->cancel : NULL;
}

int job_id(const job *j)
{
    return j ? j->id : 0;
}
