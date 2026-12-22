#include "framegen.h"
#include "framegen_mods.h"
#include "games.h"
#include "lossless.h"

#include <stdlib.h>
#include <string.h>

#define PROCS_MAX 2048
#define TITLES_MAX 1024
#define CHECKS_MAX 8
#define PRO_MODEL_PREFIX "CFI-7"

static const framegen_provider *const PROVIDERS[] = {&framegen_mods_provider};
#define NPROVIDERS (int)(sizeof(PROVIDERS) / sizeof(PROVIDERS[0]))

typedef enum { FG_OK, FG_FAIL, FG_UNKNOWN } fg_state;

typedef struct {
    const char *name;
    fg_state state;
    const char *reason;
} fg_check;

typedef struct {
    int procs_known;
    int active;
    char active_id[32];
    int console_known;
    int pro;
    char model[32];
} fg_env;

typedef struct {
    char title[16];
    char version[32];
    int installed;
    int running;
    fg_state data;
    const char *data_reason;
} fg_game;

typedef struct {
    char title[16];
    char id[32];
} start_arg;

static void read_env(fg_env *e)
{
    memset(e, 0, sizeof(*e));
    e->console_known = plat_console_model(e->model, sizeof(e->model)) == 0;
    e->pro = e->console_known && strncmp(e->model, PRO_MODEL_PREFIX, strlen(PRO_MODEL_PREFIX)) == 0;
    plat_proc *procs = calloc(PROCS_MAX, sizeof(plat_proc));
    int n = procs ? plat_proc_list(procs, PROCS_MAX) : -1;
    e->procs_known = n >= 0;
    for (int i = 0; i < NPROVIDERS && n > 0 && !e->active; i++)
        e->active = PROVIDERS[i]->active(procs, n, e->active_id, sizeof(e->active_id));
    free(procs);
}

static void read_game(const char *title, fg_game *g)
{
    memset(g, 0, sizeof(*g));
    str_copy(g->title, sizeof(g->title), title);
    g->installed = games_installed(title);
    if (g->installed)
        games_version(title, g->version, sizeof(g->version));
    char box[PS5T_PATH_MAX], data[PS5T_PATH_MAX];
    int rc = plat_title_sandbox(title, box, sizeof(box));
    g->running = rc != 0;
    g->data = FG_UNKNOWN;
    g->data_reason = "error.framegen_data_unknown";
    if (rc != 1 || snprintf(data, sizeof(data), "%s/data", box) >= (int)sizeof(data))
        return;
    g->data = fs_is_dir(data) ? FG_OK : FG_FAIL;
    g->data_reason = g->data == FG_OK ? NULL : "error.framegen_data_hidden";
}

static int version_listed(const framegen_option *o, const char *version)
{
    if (!o->versions)
        return 1;
    for (const char *const *v = o->versions; *v; v++)
        if (strcmp(*v, version) == 0)
            return 1;
    return 0;
}

static void put(fg_check *out, int *n, const char *name, fg_state state, const char *reason)
{
    out[*n].name = name;
    out[*n].state = state;
    out[*n].reason = state == FG_OK ? NULL : reason;
    (*n)++;
}

static int run_checks(const framegen_option *o, const fg_env *e, const fg_game *g, fg_check *out)
{
    int n = 0;
    put(out, &n, "installed", g->installed ? FG_OK : FG_FAIL, "error.framegen_not_installed");
    if (g->installed)
        put(out, &n, "version", o->versions && !g->version[0] ? FG_FAIL : version_listed(o, g->version) ? FG_OK : FG_FAIL,
            g->version[0] ? "error.framegen_version" : "error.framegen_version_unknown");
    put(out, &n, "console", !e->console_known && !(o->base && o->pro) ? FG_UNKNOWN
                            : (e->pro ? o->pro : o->base) ? FG_OK : FG_FAIL,
        e->console_known ? "error.framegen_console" : "error.framegen_console_unknown");
    put(out, &n, "closed", g->running ? FG_FAIL : FG_OK, "error.title_running");
    put(out, &n, "conflict", !e->procs_known ? FG_UNKNOWN : e->active ? FG_FAIL : FG_OK,
        e->procs_known ? "error.framegen_active" : "error.process_list");
    put(out, &n, "data", g->data, g->data_reason);
    if (o->lossless) {
        const char *why = lossless_blocked();
        put(out, &n, "lossless", why ? FG_FAIL : FG_OK, why);
    }
    char have[64] = "";
    if (o->provider->installed(o->id, have, sizeof(have)) && o->release && strcmp(have, o->release) != 0)
        put(out, &n, "release", FG_UNKNOWN, "error.framegen_release");
    return n;
}

static const char *first_failure(const fg_check *c, int n)
{
    for (int i = 0; i < n; i++)
        if (c[i].state == FG_FAIL)
            return c[i].reason;
    return NULL;
}

static int options_for(const char *title, framegen_option *out)
{
    int n = 0;
    for (int i = 0; i < NPROVIDERS && n < FRAMEGEN_OPTIONS_MAX; i++) {
        int got = PROVIDERS[i]->options(title, out + n, FRAMEGEN_OPTIONS_MAX - n);
        for (int k = 0; k < got; k++)
            out[n + k].provider = PROVIDERS[i];
        n += got;
    }
    return n;
}

static int find_option(const char *title, const char *id, framegen_option *out)
{
    framegen_option all[FRAMEGEN_OPTIONS_MAX];
    int n = options_for(title, all);
    for (int i = 0; i < n; i++)
        if (strcmp(all[i].id, id) == 0) {
            *out = all[i];
            return 0;
        }
    return -1;
}

static int preflight_option(const char *title, const framegen_option *o, char *err, size_t cap)
{
    fg_env env;
    fg_game game;
    fg_check checks[CHECKS_MAX];
    read_env(&env);
    read_game(title, &game);
    const char *why = first_failure(checks, run_checks(o, &env, &game, checks));
    if (!why)
        return 0;
    str_copy(err, cap, why);
    return -1;
}

int framegen_preflight(const char *title, const char *id, char *err, size_t cap)
{
    framegen_option o;
    if (find_option(title, id, &o) != 0) {
        str_copy(err, cap, "error.framegen_unsupported");
        return -1;
    }
    return preflight_option(title, &o, err, cap);
}

static void list_json(sbuf *b, const char *key, const char *const *list)
{
    sb_printf(b, ",\"%s\":[", key);
    for (int i = 0; list && list[i]; i++) {
        if (i)
            sb_putc(b, ',');
        sb_json_str(b, list[i]);
    }
    sb_putc(b, ']');
}

static void field_json(sbuf *b, const char *key, const char *value)
{
    sb_printf(b, ",\"%s\":", key);
    if (value)
        sb_json_str(b, value);
    else
        sb_puts(b, "null");
}

static void option_json(sbuf *b, const framegen_option *o, const fg_env *e, const fg_game *g)
{
    static const char *const states[] = {"ok", "fail", "unknown"};
    fg_check checks[CHECKS_MAX];
    int n = run_checks(o, e, g, checks);
    char have[64] = "";
    int installed = o->provider->installed(o->id, have, sizeof(have));
    sb_puts(b, "{\"id\":");
    sb_json_str(b, o->id);
    field_json(b, "provider", o->provider->id);
    field_json(b, "name", o->name);
    field_json(b, "author", o->author);
    field_json(b, "url", o->url);
    field_json(b, "release", o->release);
    field_json(b, "installed", installed ? have : NULL);
    list_json(b, "versions", o->versions);
    list_json(b, "needs", o->needs);
    sb_printf(b, ",\"base\":%s,\"pro\":%s,\"preferred\":%s,\"active\":%s,\"ready\":%s,\"checks\":[", o->base ? "true" : "false", o->pro ? "true" : "false",
              o->preferred ? "true" : "false",
              e->active && strcmp(e->active_id, o->id) == 0 ? "true" : "false", first_failure(checks, n) ? "false" : "true");
    for (int i = 0; i < n; i++) {
        sb_puts(b, i ? ",{\"check\":" : "{\"check\":");
        sb_json_str(b, checks[i].name);
        field_json(b, "state", states[checks[i].state]);
        field_json(b, "reason", checks[i].reason);
        sb_putc(b, '}');
    }
    sb_puts(b, "]}");
}

static int game_json(sbuf *b, const char *title, const fg_env *e, int first)
{
    framegen_option o[FRAMEGEN_OPTIONS_MAX];
    int n = options_for(title, o);
    if (n == 0)
        return 0;
    fg_game g;
    read_game(title, &g);
    sb_puts(b, first ? "{\"title\":" : ",{\"title\":");
    sb_json_str(b, title);
    field_json(b, "version", g.version[0] ? g.version : NULL);
    sb_puts(b, ",\"options\":[");
    for (int i = 0; i < n; i++) {
        if (i)
            sb_putc(b, ',');
        option_json(b, &o[i], e, &g);
    }
    sb_puts(b, "]}");
    return 1;
}

int framegen_json(const char *title, sbuf *b)
{
    fg_env env;
    read_env(&env);
    sb_puts(b, "{\"console\":");
    if (env.console_known)
        sb_json_str(b, env.model);
    else
        sb_puts(b, "null");
    sb_puts(b, ",\"games\":[");
    int found = 0;
    if (title && title[0]) {
        found = game_json(b, title, &env, 1);
    } else {
        char (*ids)[16] = calloc(TITLES_MAX, sizeof(*ids));
        int n = ids ? games_titles(ids, TITLES_MAX) : 0;
        for (int i = 0; i < n; i++)
            found += game_json(b, ids[i], &env, found == 0);
        free(ids);
    }
    sb_puts(b, "]}");
    return found;
}

static int start_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    const start_arg *a = arg;
    framegen_option o;
    if (find_option(a->title, a->id, &o) != 0) {
        str_copy(err, cap, "error.framegen_unsupported");
        return -1;
    }
    job_progress(j, 2, "job.checking", o.name);
    if (preflight_option(a->title, &o, err, cap) != 0 || o.provider->start(&o, j, err, cap) != 0)
        return -1;
    sb_puts(res, "{\"started\":");
    sb_json_str(res, o.id);
    sb_putc(res, '}');
    return 0;
}

int framegen_start_submit(const char *title, const char *id)
{
    if (!is_title_id(title) || !id || !id[0] || strlen(id) >= sizeof(((start_arg *)0)->id))
        return -2;
    start_arg *a = calloc(1, sizeof(*a));
    if (!a)
        return -1;
    str_copy(a->title, sizeof(a->title), title);
    str_copy(a->id, sizeof(a->id), id);
    char key[56];
    snprintf(key, sizeof(key), "%s/%s", a->title, a->id);
    return jobs_submit_key("framegen.start", key, LANE_LOCAL, start_job, a, free);
}

int framegen_stop_submit(const char *title, const char *id)
{
    framegen_option o;
    if (!is_title_id(title) || !id || find_option(title, id, &o) != 0)
        return -2;
    return o.provider->stop_submit(o.id);
}
