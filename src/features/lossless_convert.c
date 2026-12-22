#include "lossless_convert.h"
#include "awake.h"
#include "framegen_mods.h"
#include "lossless.h"
#include "lossless_file.h"
#include "payloads.h"
#include "../core/changes.h"
#include "../core/config.h"
#include "../core/fspolicy.h"
#include "../core/jobs.h"
#include "../core/json.h"
#include "../core/log.h"
#include "../core/sha256.h"
#include "../platform/platform.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define FLOW_DEFAULT 50
#define POLL_MS 200
#define POLLS_PER_S (1000 / POLL_MS)
#define SILENT_S 20
#define PROCS_MAX 2048
#define TRIES_MAX 2
#define LOADER_TRIES 5
#define GONE_POLLS 10
#define SIZE_MIN 256

static const struct {
    const char *id;
    int code;
} MODELS[LSFG_MODELS] = {[LSFG_31_FAST] = {"3.1-fast", 1}, [LSFG_31] = {"3.1", 0}, [LSFG_4] = {"4", 2}};
static const int FLOWS[] = {25, 33, 50, 75, 100};
#define NFLOWS (int)(sizeof(FLOWS) / sizeof(FLOWS[0]))

typedef struct {
    int model;
    int flow;
    int width;
    int height;
} lsfg_choice;

typedef struct {
    lsfg_choice choice;
    lsfg_choice made;
    char made_from[65];
    char made_pack[65];
    int pending;
    char error[64];
} lsfg_record;

typedef struct {
    const char *url;
    char sha[65];
    int limit_s;
} lsfg_helper;

typedef struct {
    int ran;
} convert_arg;

typedef struct {
    char word[16];
    int pid;
    unsigned done;
    unsigned total;
} helper_state;

static pthread_mutex_t g_submit = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static lsfg_record g_rec = {.choice = {.model = LSFG_31_FAST, .flow = FLOW_DEFAULT}};
static unsigned g_order;
static int g_want;
static int g_busy;
static int g_job;
static int g_stopping;
static int g_resume;

static int model_of(const char *id)
{
    for (int i = 0; i < LSFG_MODELS; i++)
        if (strcmp(MODELS[i].id, id) == 0)
            return i;
    return -1;
}

static int flow_ok(int flow)
{
    for (int i = 0; i < NFLOWS; i++)
        if (FLOWS[i] == flow)
            return 1;
    return 0;
}

static void record_path(char *out, size_t cap)
{
    config_path(out, cap, "lossless.json");
}

static void helper_path(char *out, size_t cap)
{
    config_path(out, cap, LSFG_HELPER_ELF);
}

static void helper_info(lsfg_helper *h)
{
    h->url = LSFG_HELPER_URL;
    str_copy(h->sha, sizeof(h->sha), LSFG_HELPER_SHA256);
    h->limit_s = LSFG_LIMIT_S;
    if (plat_is_console())
        return;
    const char *url = getenv("PS5T_LSFG_URL"), *sha = getenv("PS5T_LSFG_SHA256"), *limit = getenv("PS5T_LSFG_LIMIT");
    if (url)
        h->url = url;
    if (sha)
        str_copy(h->sha, sizeof(h->sha), sha);
    if (limit && atoi(limit) > 0)
        h->limit_s = atoi(limit);
}

static void choice_json(sbuf *b, const lsfg_choice *c)
{
    sb_puts(b, "\"model\":");
    sb_json_str(b, MODELS[c->model].id);
    sb_printf(b, ",\"flow\":%d", c->flow);
}

static int choice_read(const jval *o, lsfg_choice *c)
{
    int model = model_of(json_str(o, "model", "")), flow = (int)json_int(o, "flow", 0, 0, 100);
    if (model < 0 || !flow_ok(flow))
        return -1;
    c->model = model;
    c->flow = flow;
    return 0;
}

static void save_locked(void)
{
    sbuf b;
    sb_init(&b);
    sb_putc(&b, '{');
    choice_json(&b, &g_rec.choice);
    sb_printf(&b, ",\"pending\":%d,\"error\":", g_rec.pending);
    sb_json_str(&b, g_rec.error);
    if (g_rec.made_pack[0]) {
        sb_puts(&b, ",\"made\":{");
        choice_json(&b, &g_rec.made);
        sb_puts(&b, ",\"from\":");
        sb_json_str(&b, g_rec.made_from);
        sb_puts(&b, ",\"pack\":");
        sb_json_str(&b, g_rec.made_pack);
        sb_putc(&b, '}');
    }
    sb_putc(&b, '}');
    char path[PS5T_PATH_MAX];
    record_path(path, sizeof(path));
    if (b.oom || fs_write_atomic(path, b.p, b.len, 0644) != 0)
        log_msg("lossless: conversion record not saved");
    sb_free(&b);
}

static void load_locked(void)
{
    char path[PS5T_PATH_MAX], *text = NULL;
    size_t len = 0;
    record_path(path, sizeof(path));
    if (fs_read_all(path, &text, &len, 4096) != 0)
        return;
    jval *o = json_parse(text, len);
    free(text);
    choice_read(o, &g_rec.choice);
    g_rec.pending = (int)json_int(o, "pending", 0, 0, TRIES_MAX);
    const char *error = json_str(o, "error", "");
    if (strncmp(error, "lossless.", 9) == 0 || strncmp(error, "error.", 6) == 0)
        str_copy(g_rec.error, sizeof(g_rec.error), error);
    const jval *made = json_get(o, "made");
    if (made && choice_read(made, &g_rec.made) == 0) {
        str_copy(g_rec.made_from, sizeof(g_rec.made_from), json_str(made, "from", ""));
        str_copy(g_rec.made_pack, sizeof(g_rec.made_pack), json_str(made, "pack", ""));
    }
    json_free(o);
}

int lossless_convert_wanted(unsigned order)
{
    pthread_mutex_lock(&g_lock);
    int same = g_want && !g_stopping && g_order == order;
    pthread_mutex_unlock(&g_lock);
    return same;
}

static int stopped(job *j, unsigned order)
{
    pthread_mutex_lock(&g_lock);
    int end = g_stopping;
    pthread_mutex_unlock(&g_lock);
    return end || job_cancelled(j) || (order && !lossless_convert_wanted(order));
}

static int fail(char *err, size_t cap, const char *key)
{
    str_copy(err, cap, key);
    return -1;
}

static int helpers(int sig)
{
    plat_proc *procs = calloc(PROCS_MAX, sizeof(plat_proc));
    int n = procs ? plat_proc_list(procs, PROCS_MAX) : -1, found = 0;
    for (int i = 0; i < n; i++)
        if (strcmp(procs[i].name, LSFG_HELPER_ELF) == 0) {
            found++;
            if (sig)
                plat_proc_signal(procs[i].pid, sig);
        }
    free(procs);
    return n > 0 ? found : -1;
}

static void end_helper(int polls)
{
    for (; polls > 0 && helpers(0) > 0; polls--)
        sleep_ms(POLL_MS);
    for (int i = 0; i < GONE_POLLS && helpers(SIGKILL) > 0; i++)
        sleep_ms(POLL_MS);
}

static int get_helper(job *j, const lsfg_helper *h, char *path, size_t pcap, char *err, size_t cap)
{
    char have[65];
    helper_path(path, pcap);
    int there = fs_is_file(path) && sha256_file_hex(path, have) == 0 && strcasecmp(have, h->sha) == 0;
    if (!fs_space_ok(ps5t_data_dir(), LOSSLESS_PACK_MAX + (there ? 0 : LSFG_HELPER_BYTES), fsp_space_margin(LOSSLESS_DIR)))
        return fail(err, cap, "lossless.no_space");
    if (there)
        return 0;
    if (payloads_fetch(j, h->url, h->sha, path, err, cap) == 0)
        return 0;
    if (strcmp(err, "error.download_failed") == 0)
        str_copy(err, cap, "lossless.no_converter");
    return -1;
}

static void order_files(const char *id, char *order, char *state, char *pack)
{
    char dir[PS5T_PATH_MAX];
    ps5t_path(dir, sizeof(dir), LOSSLESS_DIR);
    snprintf(order, PS5T_PATH_MAX, "%s/.ps5t-convert.tmp", dir);
    snprintf(state, PS5T_PATH_MAX, "%s/.ps5t-%s-state.tmp", dir, id);
    snprintf(pack, PS5T_PATH_MAX, "%s/.ps5t-%s-pack.tmp", dir, id);
}

static int read_state(const char *path, helper_state *s)
{
    char *text = NULL;
    size_t len = 0;
    memset(s, 0, sizeof(*s));
    if (fs_read_all(path, &text, &len, 256) != 0)
        return -1;
    int ok = sscanf(text, "%15s %d %u %u", s->word, &s->pid, &s->done, &s->total) == 4;
    free(text);
    return ok ? 0 : -1;
}

static int gone(int pid)
{
    plat_proc *procs = calloc(PROCS_MAX, sizeof(plat_proc));
    int n = procs ? plat_proc_list(procs, PROCS_MAX) : -1, alive = 0;
    for (int i = 0; i < n; i++)
        alive |= procs[i].pid == pid;
    free(procs);
    return n > 0 && !alive;
}

static int watch_helper(job *j, unsigned order, const char *path, int limit_s, char *err, size_t cap)
{
    static const char *const answers[][2] = {{"space", "lossless.no_space"}, {"write", "lossless.write_failed"}, {"dll", "lossless.reason_missing"},
                                             {"memory", "error.out_of_memory"}, {"convert", "lossless.convert_failed"}};
    helper_state s;
    int missing = 0;
    for (int poll = 1;; poll++) {
        sleep_ms(POLL_MS);
        if (stopped(j, order))
            return fail(err, cap, "error.cancelled");
        int known = read_state(path, &s) == 0;
        if (known && strcmp(s.word, "ok") == 0)
            return 0;
        for (size_t i = 0; known && i < sizeof(answers) / sizeof(answers[0]); i++)
            if (strcmp(s.word, answers[i][0]) == 0)
                return fail(err, cap, answers[i][1]);
        if (missing)
            return fail(err, cap, "lossless.convert_crashed");
        if (known && s.total)
            job_progress(j, 70 + (int)(25u * (s.done < s.total ? s.done : s.total) / s.total), "job.converting", NULL);
        if (poll > limit_s * POLLS_PER_S || (!known && poll > SILENT_S * POLLS_PER_S))
            return fail(err, cap, "lossless.convert_timeout");
        missing = known && poll % POLLS_PER_S == 0 && gone(s.pid);
    }
}

static int run_helper(job *j, unsigned order, const lsfg_choice *c, const char *elf, const lsfg_helper *h, lsfg_record *made, char *err, size_t cap)
{
    char id[17], request[PS5T_PATH_MAX], state[PS5T_PATH_MAX], pack[PS5T_PATH_MAX], text[256];
    const char *dll = lossless_source(c->model, made->made_from);
    if (!dll)
        return fail(err, cap, "lossless.reason_missing");
    uint8_t rnd[8];
    arc4random_buf(rnd, sizeof(rnd));
    hex_encode(id, rnd, sizeof(rnd));
    order_files(id, request, state, pack);
    int n = snprintf(text, sizeof(text), "lsfg-convert 1\nid %s\ndll %s\nmodel %d\nflow %d\nsize %d %d\nhalf 1\nlimit %d\n", id, dll, MODELS[c->model].code,
                     c->flow, c->width ? c->width : LOSSLESS_PACK_W, c->height ? c->height : LOSSLESS_PACK_H, h->limit_s);
    end_helper(0);
    if (stopped(j, order))
        return fail(err, cap, "error.cancelled");
    if (fs_write_atomic(request, text, (size_t)n, 0600) != 0)
        return fail(err, cap, errno == ENOSPC || errno == EDQUOT ? "lossless.no_space" : "lossless.write_failed");
    job_progress(j, 70, "job.converting", NULL);
    int rc = -1;
    for (int i = 0; i < LOADER_TRIES && rc != 0 && !stopped(j, order); i++) {
        if (i)
            sleep_ms(1000);
        rc = payloads_run_file(elf, j, err, cap);
        if (rc != 0 && strcmp(err, "error.elfldr_unreachable") != 0)
            break;
    }
    if (rc == 0)
        rc = watch_helper(j, order, state, h->limit_s, err, cap);
    unlink(request);
    end_helper(rc == 0 ? POLLS_PER_S : 0);
    if (rc == 0) {
        const char *why = order ? lossless_take_pack(pack, order, made->made_pack) : lossless_take_size(pack, MODELS[c->model].id, c->width, c->height);
        if (why)
            rc = fail(err, cap, why);
    }
    unlink(state);
    unlink(pack);
    return rc;
}

static int convert_once(job *j, unsigned order, const lsfg_choice *c, lsfg_record *made, char *err, size_t cap)
{
    lsfg_helper h;
    char elf[PS5T_PATH_MAX];
    helper_info(&h);
    job_progress(j, 5, "job.checking", "LSFG");
    if (get_helper(j, &h, elf, sizeof(elf), err, cap) != 0)
        return -1;
    for (int again = 1;; again = 0) {
        int64_t wall = plat_wall_clock(), mono = now_mono_ms();
        int rc = run_helper(j, order, c, elf, &h, made, err, cap);
        int broke = rc != 0 && (strcmp(err, "lossless.convert_crashed") == 0 || strcmp(err, "lossless.convert_timeout") == 0);
        if (!again || !broke || !awake_woke(plat_wall_clock() - wall, now_mono_ms() - mono))
            return rc;
        log_msg("lossless: the console slept during the conversion, trying again");
    }
}

static int in_use(void)
{
    int count = 0;
    const framegen_mod *mods = framegen_mods(&count);
    plat_proc *procs = calloc(PROCS_MAX, sizeof(plat_proc));
    int n = procs ? plat_proc_list(procs, PROCS_MAX) : -1, used = 0;
    char active[32] = "";
    if (n > 0 && framegen_mods_provider.active(procs, n, active, sizeof(active)))
        for (int i = 0; i < count; i++)
            for (const framegen_mod_game *g = mods[i].games; mods[i].lossless && strcmp(mods[i].id, active) == 0 && g->title; g++)
                used |= plat_title_running(g->title) > 0;
    free(procs);
    return used;
}

static void drop_helper(void)
{
    char path[PS5T_PATH_MAX];
    helper_path(path, sizeof(path));
    unlink(path);
}

static int size_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    lsfg_choice c = *(const lsfg_choice *)arg;
    lsfg_record made;
    memset(&made, 0, sizeof(made));
    pthread_mutex_lock(&g_lock);
    c.flow = g_rec.choice.flow;
    pthread_mutex_unlock(&g_lock);
    if (convert_once(j, 0, &c, &made, err, cap) != 0)
        return -1;
    log_msg("lossless: pack ready for %d x %d (LSFG %s, flow %d%%)", c.width, c.height, MODELS[c.model].id, c.flow);
    sb_putc(res, '{');
    choice_json(res, &c);
    sb_printf(res, ",\"width\":%d,\"height\":%d}", c.width, c.height);
    return 0;
}

int lossless_convert_can(const char *model)
{
    int m = model_of(model);
    return m >= 0 && lossless_models() & 1u << m;
}

int lossless_convert_size(const char *model, int width, int height)
{
    char key[48];
    if (!lossless_convert_can(model) || width < SIZE_MIN || height < SIZE_MIN || width > LOSSLESS_PACK_W || height > LOSSLESS_PACK_H)
        return -1;
    lsfg_choice *a = calloc(1, sizeof(*a));
    if (!a)
        return -1;
    *a = (lsfg_choice){model_of(model), 0, width, height};
    snprintf(key, sizeof(key), "%dx%d-%s", width, height, model);
    return jobs_submit_key("lossless.convert", key, LANE_LOCAL, size_job, a, free);
}

static void remake_sizes(void)
{
    char dir[PS5T_PATH_MAX], path[PS5T_PATH_MAX];
    ps5t_path(dir, sizeof(dir), LOSSLESS_DIR);
    DIR *d = opendir(dir);
    for (struct dirent *e = d ? readdir(d) : NULL; e; e = readdir(d)) {
        int w, h, at = 0;
        char model[16] = "";
        if (sscanf(e->d_name, "%4dx%4d-%n", &w, &h, &at) != 2 || !at || !glob_match("*.ngp", e->d_name + at))
            continue;
        snprintf(model, sizeof(model), "%.*s", (int)strlen(e->d_name + at) - 4, e->d_name + at);
        if (lossless_convert_size(model, w, h) < 0 && snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) < (int)sizeof(path))
            unlink(path);
    }
    if (d)
        closedir(d);
}

static int convert_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    ((convert_arg *)arg)->ran = 1;
    lsfg_record made;
    for (;;) {
        pthread_mutex_lock(&g_lock);
        unsigned order = g_order;
        memset(&made, 0, sizeof(made));
        made.made = g_rec.choice;
        int want = g_want;
        pthread_mutex_unlock(&g_lock);
        int rc = want ? convert_once(j, order, &made.made, &made, err, cap) : fail(err, cap, "error.cancelled");
        pthread_mutex_lock(&g_lock);
        if (g_stopping || (g_want && g_order != order && !job_cancelled(j))) {
            int end = g_stopping;
            g_busy = !end;
            pthread_mutex_unlock(&g_lock);
            if (end)
                return fail(err, cap, "error.cancelled");
            continue;
        }
        want = g_want;
        g_want = g_busy = 0;
        if (want) {
            g_rec.pending = 0;
            str_copy(g_rec.error, sizeof(g_rec.error), rc == 0 ? "" : err);
            if (rc == 0) {
                g_rec.made = made.made;
                str_copy(g_rec.made_from, sizeof(g_rec.made_from), made.made_from);
                str_copy(g_rec.made_pack, sizeof(g_rec.made_pack), made.made_pack);
            }
            save_locked();
        }
        pthread_mutex_unlock(&g_lock);
        if (!lossless_models())
            drop_helper();
        if (rc != 0)
            return -1;
        remake_sizes();
        log_msg("lossless: pack ready (LSFG %s, flow %d%%)", MODELS[made.made.model].id, made.made.flow);
        sb_putc(res, '{');
        choice_json(res, &made.made);
        sb_printf(res, ",\"running\":%s}", in_use() ? "true" : "false");
        return 0;
    }
}

static void convert_arg_free(void *p)
{
    convert_arg *a = p;
    if (!a->ran) {
        pthread_mutex_lock(&g_lock);
        g_busy = 0;
        if (g_want && !g_stopping) {
            g_want = g_rec.pending = 0;
            str_copy(g_rec.error, sizeof(g_rec.error), "error.cancelled");
            save_locked();
        }
        pthread_mutex_unlock(&g_lock);
    }
    free(a);
}

static int request(const lsfg_choice *c, int tries)
{
    pthread_mutex_lock(&g_submit);
    pthread_mutex_lock(&g_lock);
    int fresh = !g_busy;
    g_rec.choice = *c;
    g_rec.pending = tries;
    g_rec.error[0] = 0;
    g_order++;
    g_want = g_busy = 1;
    g_resume = 0;
    save_locked();
    pthread_mutex_unlock(&g_lock);
    if (fresh) {
        convert_arg *a = calloc(1, sizeof(*a));
        int id = a ? jobs_submit("lossless.convert", LANE_LOCAL, convert_job, a, convert_arg_free) : -1;
        pthread_mutex_lock(&g_lock);
        g_job = id;
        if (!a)
            g_busy = g_want = 0;
        pthread_mutex_unlock(&g_lock);
    }
    pthread_mutex_lock(&g_lock);
    int id = g_job;
    pthread_mutex_unlock(&g_lock);
    pthread_mutex_unlock(&g_submit);
    changes_bump(CH_PAYLOADS);
    return id;
}

int lossless_convert_submit(const char *model, int flow)
{
    lsfg_choice c = {.model = model_of(model), .flow = flow};
    if (c.model < 0 || !flow_ok(flow) || !(lossless_models() & 1u << c.model))
        return -2;
    return request(&c, 1);
}

void lossless_convert_imported(unsigned models)
{
    if (!models)
        return;
    char from[65] = "", pack[65] = "";
    pthread_mutex_lock(&g_lock);
    lsfg_record r = g_rec;
    int busy = g_busy;
    pthread_mutex_unlock(&g_lock);
    for (int i = 0; !(models & 1u << r.choice.model) && i < LSFG_MODELS; i++)
        if (models & 1u << i)
            r.choice.model = i;
    lossless_source(r.choice.model, from);
    if (!busy && lossless_pack_sha(pack) &&
        (strcmp(pack, r.made_pack) != 0 || (strcmp(from, r.made_from) == 0 && r.made.model == r.choice.model && r.made.flow == r.choice.flow)))
        return;
    request(&r.choice, 1);
}

void lossless_convert_forget(int files)
{
    pthread_mutex_lock(&g_lock);
    g_order++;
    g_want = g_resume = 0;
    g_rec.pending = 0;
    g_rec.error[0] = 0;
    if (files) {
        char path[PS5T_PATH_MAX];
        record_path(path, sizeof(path));
        unlink(path);
        memset(&g_rec, 0, sizeof(g_rec));
        g_rec.choice = (lsfg_choice){.model = LSFG_31_FAST, .flow = FLOW_DEFAULT};
        if (!g_busy)
            drop_helper();
    } else if (g_busy) {
        save_locked();
    }
    pthread_mutex_unlock(&g_lock);
}

void lossless_convert_load(void)
{
    unsigned models = lossless_models();
    pthread_mutex_lock(&g_lock);
    load_locked();
    if (g_rec.pending >= TRIES_MAX) {
        g_rec.pending = 0;
        str_copy(g_rec.error, sizeof(g_rec.error), "lossless.convert_crashed");
        save_locked();
    }
    g_resume = g_rec.pending && (models & 1u << g_rec.choice.model);
    pthread_mutex_unlock(&g_lock);
}

void lossless_convert_start(void)
{
    pthread_mutex_lock(&g_lock);
    int resume = g_resume;
    int tries = g_rec.pending;
    lsfg_choice c = g_rec.choice;
    pthread_mutex_unlock(&g_lock);
    if (resume)
        request(&c, tries + 1);
}

void lossless_convert_stop(void)
{
    pthread_mutex_lock(&g_lock);
    g_stopping = 1;
    pthread_mutex_unlock(&g_lock);
}

const char *lossless_convert_reason(void)
{
    pthread_mutex_lock(&g_lock);
    int busy = g_resume || (g_busy && g_want);
    pthread_mutex_unlock(&g_lock);
    return busy ? "lossless.reason_converting" : "lossless.reason_none";
}

void lossless_convert_json(sbuf *b, unsigned models, const char *pack_sha)
{
    pthread_mutex_lock(&g_lock);
    int busy = g_resume || (g_busy && g_want);
    sb_printf(b, "{\"state\":\"%s\",\"error\":", busy ? "converting" : g_rec.error[0] ? "failed" : pack_sha[0] ? "ready" : "none");
    sb_json_str(b, busy ? "" : g_rec.error);
    sb_putc(b, ',');
    choice_json(b, &g_rec.choice);
    sb_printf(b, ",\"job\":%d,\"models\":[", busy ? g_job : 0);
    for (int i = 0, n = 0; i < LSFG_MODELS; i++)
        if (models & 1u << i) {
            if (n++)
                sb_putc(b, ',');
            sb_json_str(b, MODELS[i].id);
        }
    sb_puts(b, "],\"flows\":[");
    for (int i = 0; i < NFLOWS; i++)
        sb_printf(b, i ? ",%d" : "%d", FLOWS[i]);
    sb_puts(b, "],\"pack\":");
    if (pack_sha[0] && strcmp(pack_sha, g_rec.made_pack) == 0) {
        sb_putc(b, '{');
        choice_json(b, &g_rec.made);
        sb_putc(b, '}');
    } else {
        sb_puts(b, "null");
    }
    sb_putc(b, '}');
    pthread_mutex_unlock(&g_lock);
}
