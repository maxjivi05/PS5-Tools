#include "setup.h"
#include "bootlist.h"
#include "guard.h"
#include "kraken.h"
#include "payloads.h"
#include "setup_rules.h"
#include "smp.h"
#include "../core/config.h"
#include "../core/jobs.h"
#include "../core/log.h"
#include "../core/sha256.h"
#include "../platform/platform.h"

#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define LISTED_MAX (BOOTLIST_MAX * 4)
#define VARIANTS_MAX 8
#define GROUP_MAX 32
#define PROCS_MAX 2048

typedef struct {
    payload_ident who;
    int recognised;
} kstuff_variant;

typedef struct {
    int firmware;
    const kstuff_rule *rule;
    bootlist_entry *list;
    int nlist;
    int nvariants;
    kstuff_variant variants[VARIANTS_MAX];
    payload_info pick;
    int pick_listed;
    int pick_own;
    int pick_proven;
    int kstuff_loaded;
    const mount_rule *mounter;
    const mount_rule *other;
    payload_info smp;
    int smp_listed;
    smp_config config;
    int backpork_listed;
    int backpork_pid;
    int other_listed;
    int other_pid;
    int other_old;
    char goal[16];
    int chosen;
} setup_view;

typedef struct {
    char goal[16];
    int kstuff;
    int smp;
    int boot_kstuff;
    int boot_smp;
    int bind;
    int fix_kstuff;
    int fix_backpork;
    int fix_mounter;
    int confirmed;
} setup_choice;

static const char *base_of(const char *line)
{
    const char *b = strrchr(line, '/');
    return b ? b + 1 : line;
}

static int is_backpork(const char *name)
{
    return strcasestr(name, "backpork") != NULL;
}

static int is_other(const setup_view *v, const char *name)
{
    return strcasestr(name, v->other->id) != NULL;
}

static int is_smp(const setup_view *v)
{
    return strcmp(v->mounter->id, SMP_ID) == 0;
}

static void goal_path(char *out, size_t cap)
{
    config_path(out, cap, "setup.json");
}

static int goal_read(char *out, size_t cap)
{
    char path[PS5T_PATH_MAX], *text = NULL;
    size_t len = 0;
    out[0] = 0;
    goal_path(path, sizeof(path));
    if (fs_read_all(path, &text, &len, 4096) != 0)
        return 0;
    jval *o = json_parse(text, len);
    free(text);
    const setup_goal *g = setup_goal_find(json_str(o, "goal", ""));
    json_free(o);
    if (g)
        str_copy(out, cap, g->id);
    return g != NULL;
}

static int goal_write(const char *goal)
{
    char path[PS5T_PATH_MAX], text[64];
    goal_path(path, sizeof(path));
    int n = snprintf(text, sizeof(text), "{\"goal\":\"%s\"}", goal);
    return fs_write_atomic(path, text, (size_t)n, 0644);
}

static int listed_smp_fits(const setup_view *v, const bootlist_entry *e)
{
    char path[PS5T_PATH_MAX], sha[65];
    payload_ident who;
    bootlist_file(e, path, sizeof(path));
    if (sha256_file_hex(path, sha) != 0)
        return 0;
    payloads_ident(e->line, sha, &who);
    return setup_smp_fits(v->firmware, who.version);
}

static void view_lists(setup_view *v)
{
    v->list = calloc(LISTED_MAX, sizeof(*v->list));
    v->nlist = v->list ? bootlist_entries(v->list, LISTED_MAX) : 0;
    for (int i = 0; i < v->nlist; i++) {
        const bootlist_entry *e = &v->list[i];
        payload_ident who;
        payloads_ident(e->line, e->sha, &who);
        v->smp_listed |= strcmp(who.id, v->mounter->id) == 0;
        if (is_other(v, base_of(e->line))) {
            v->other_listed = 1;
            v->other_old |= !listed_smp_fits(v, e);
        }
        v->backpork_listed |= is_backpork(base_of(e->line));
        if (!e->kernel || !e->sha[0] || strcmp(who.family, g_setup_order.then) != 0)
            continue;
        int seen = 0;
        for (int k = 0; k < v->nvariants; k++)
            seen |= strcmp(v->variants[k].who.sha, who.sha) == 0;
        if (seen || v->nvariants == VARIANTS_MAX)
            continue;
        kstuff_variant *k = &v->variants[v->nvariants++];
        k->who = who;
        k->recognised = who.version[0] != 0;
        if (!k->recognised)
            str_copy_utf8(k->who.name, sizeof(k->who.name), base_of(e->line));
    }
}

static void view_procs(setup_view *v)
{
    plat_proc *p = calloc(PROCS_MAX, sizeof(*p));
    int n = p ? plat_proc_list(p, PROCS_MAX) : 0;
    for (int i = 0; i < n; i++)
        if (is_backpork(p[i].name))
            v->backpork_pid = p[i].pid;
        else if (is_other(v, p[i].name))
            v->other_pid = p[i].pid;
    free(p);
}

static int usable(const setup_view *v, const kstuff_variant *k)
{
    return !k->recognised || !v->rule || setup_kstuff_fits(v->rule, k->who.id);
}

static void view_pick(setup_view *v)
{
    for (int i = 0; i < v->nvariants * 2; i++) {
        const kstuff_variant *k = &v->variants[i % v->nvariants];
        if (!usable(v, k) || k->recognised != (i < v->nvariants))
            continue;
        if (!k->recognised || payloads_info(k->who.id, &v->pick) != 0) {
            memset(&v->pick, 0, sizeof(v->pick));
            str_copy(v->pick.name, sizeof(v->pick.name), k->who.name);
            v->pick.installed = 1;
            v->pick_own = 1;
        }
        str_copy(v->pick.id, sizeof(v->pick.id), k->who.id);
        str_copy(v->pick.version, sizeof(v->pick.version), k->who.version);
        str_copy(v->pick.sha, sizeof(v->pick.sha), k->who.sha);
        v->pick_listed = 1;
        v->pick_proven = guard_proven(k->who.sha);
        return;
    }
    if (!v->rule)
        return;
    char ids[GROUP_MAX][32];
    int n = payloads_group(g_setup_order.then, ids, GROUP_MAX);
    for (int i = 0; i < n; i++) {
        payload_info p;
        if (setup_kstuff_fits(v->rule, ids[i]) && payloads_info(ids[i], &p) == 0 && p.installed && guard_proven(p.sha)) {
            v->pick = p;
            v->pick_proven = 1;
            return;
        }
    }
    if (payloads_info(v->rule->id, &v->pick) != 0)
        memset(&v->pick, 0, sizeof(v->pick));
}

static int prefers_smp(const setup_view *v)
{
    payload_info smp, now;
    if (is_smp(v) || v->other_old || payloads_info(v->other->id, &smp) != 0 || !smp.installed || !setup_smp_fits(v->firmware, smp.version))
        return 0;
    if (payloads_info(v->mounter->id, &now) == 0 && now.running)
        return 0;
    return !v->smp_listed && (v->other_listed || v->other_pid || !now.installed);
}

static void view_load(setup_view *v)
{
    memset(v, 0, sizeof(*v));
    v->firmware = plat_firmware();
    v->rule = setup_kstuff(v->firmware);
    v->mounter = setup_mounter(v->firmware);
    v->other = setup_mounter_other(v->mounter);
    view_lists(v);
    view_procs(v);
    if (prefers_smp(v)) {
        const mount_rule *smp = v->other;
        v->other = v->mounter;
        v->mounter = smp;
        v->smp_listed = v->other_listed;
        v->other_listed = 0;
        v->other_pid = 0;
    }
    view_pick(v);
    v->kstuff_loaded = payloads_kernel_loaded(g_setup_order.then);
    if (payloads_info(v->mounter->id, &v->smp) != 0) {
        str_copy(v->smp.id, sizeof(v->smp.id), v->mounter->id);
        str_copy(v->smp.name, sizeof(v->smp.name), v->mounter->name);
    }
    if (is_smp(v))
        smp_read(&v->config);
    else
        kraken_read(&v->config);
    v->chosen = goal_read(v->goal, sizeof(v->goal));
    if (!v->chosen && (v->smp.installed || v->smp.running || v->smp_listed))
        str_copy(v->goal, sizeof(v->goal), "games");
    else if (!v->chosen && (v->kstuff_loaded || v->nvariants || v->pick.installed))
        str_copy(v->goal, sizeof(v->goal), "apps");
}

static void view_free(setup_view *v)
{
    free(v->list);
    v->list = NULL;
}

static int is_conflict(const setup_view *v, const kstuff_variant *k)
{
    return !(v->pick_listed && strcmp(k->who.sha, v->pick.sha) == 0);
}

static int conflicts(const setup_view *v)
{
    int n = 0;
    for (int i = 0; i < v->nvariants; i++)
        n += is_conflict(v, &v->variants[i]);
    return n;
}

static int backpork_conflict(const setup_view *v)
{
    return (v->backpork_listed || v->backpork_pid) && v->config.fakelib;
}

static int mounter_conflict(const setup_view *v)
{
    return v->other_listed || v->other_pid;
}

static int page_port(const setup_view *v)
{
    return is_smp(v) ? smp_proxy_port() : 0;
}

static void put_flag(sbuf *b, const char *key, int on)
{
    sb_printf(b, ",\"%s\":%s", key, on ? "true" : "false");
}

static void put_text(sbuf *b, const char *key, const char *v)
{
    sb_printf(b, ",\"%s\":", key);
    sb_json_str(b, v);
}

static void put_item(sbuf *b, const payload_info *p, int listed, int loaded)
{
    sb_puts(b, "{\"id\":");
    sb_json_str(b, p->id);
    put_text(b, "name", p->name);
    put_text(b, "version", p->version);
    put_flag(b, "installed", p->installed);
    put_flag(b, "listed", listed);
    put_flag(b, "loaded", loaded);
}

static void put_check(sbuf *b, int *n, const char *what, const char *state)
{
    sb_printf(b, "%s{\"what\":\"%s\",\"state\":\"%s\"}", (*n)++ ? "," : "", what, state);
}

static void put_checks(sbuf *b, const setup_view *v)
{
    const setup_goal *g = setup_goal_find(v->goal);
    int n = 0;
    sb_puts(b, ",\"checks\":[");
    if (g && g->kstuff)
        put_check(b, &n, "kstuff", v->kstuff_loaded ? "ok" : v->pick.installed ? "not_loaded" : v->pick.name[0] ? "missing" : "unknown");
    if (g && g->smp) {
        put_check(b, &n, "smp", v->smp.running ? "ok" : v->smp.installed || v->smp_listed ? "not_loaded" : "missing");
        if (v->config.state == SMP_BROKEN)
            put_check(b, &n, "smp_config", "broken");
        if (backpork_conflict(v))
            put_check(b, &n, "backpork", "conflict");
        if (mounter_conflict(v))
            put_check(b, &n, "mounter", "conflict");
        if (v->config.enabled && !smp_is_local(&v->config) && (v->smp.running || v->smp.installed))
            put_check(b, &n, "smp_open", "warn");
        else if (page_port(v) && !smp_has_login())
            put_check(b, &n, "smp_password", "warn");
    }
    if (g && g->kstuff && conflicts(v))
        put_check(b, &n, "kstuff_other", "conflict");
    sb_putc(b, ']');
}

static void put_goals(sbuf *b)
{
    int n;
    const setup_goal *g = setup_goals(&n);
    sb_puts(b, ",\"goals\":[");
    for (int i = 0; i < n; i++) {
        sb_printf(b, "%s{\"id\":\"%s\"", i ? "," : "", g[i].id);
        put_flag(b, "kstuff", g[i].kstuff);
        put_flag(b, "smp", g[i].smp);
        sb_putc(b, '}');
    }
    sb_putc(b, ']');
}

void setup_json(sbuf *b)
{
    static const char *const trust[] = {"trusted", "unproven", "test"};
    setup_view v;
    smp_proxy_refresh();
    view_load(&v);
    char fw[16] = "";
    if (v.firmware)
        snprintf(fw, sizeof(fw), "%x.%02x", v.firmware >> 8, v.firmware & 0xff);
    sb_puts(b, "{\"firmware\":");
    sb_json_str(b, fw);
    put_text(b, "goal", v.goal);
    put_flag(b, "chosen", v.chosen);
    put_flag(b, "early", setup_is_early(v.firmware));
    put_goals(b);
    sb_puts(b, ",\"kstuff\":");
    if (v.pick.name[0]) {
        put_item(b, &v.pick, v.pick_listed, v.kstuff_loaded);
        put_text(b, "trust", v.pick_proven || v.pick_own || !v.rule ? "trusted" : trust[v.rule->trust]);
        put_flag(b, "proven", v.pick_proven);
        put_flag(b, "own", v.pick_own);
        sb_putc(b, '}');
    } else {
        sb_puts(b, "null");
    }
    sb_puts(b, ",\"others\":[");
    for (int i = 0, n = 0; i < v.nvariants; i++)
        if (is_conflict(&v, &v.variants[i])) {
            if (n++)
                sb_putc(b, ',');
            sb_json_str(b, v.variants[i].who.name);
        }
    sb_puts(b, "],\"smp\":");
    put_item(b, &v.smp, v.smp_listed, v.smp.running);
    sb_printf(b, ",\"port\":%d,\"proxy\":%d", v.config.port, page_port(&v));
    put_text(b, "label", v.mounter->name);
    put_flag(b, "local", smp_is_local(&v.config));
    put_flag(b, "can_bind", is_smp(&v) && (v.config.state == SMP_MISSING || v.config.state == SMP_READY) && !smp_is_local(&v.config));
    put_flag(b, "new", v.config.state == SMP_MISSING);
    sb_putc(b, '}');
    put_flag(b, "backpork", backpork_conflict(&v));
    put_text(b, "mounter", mounter_conflict(&v) ? v.other->name : "");
    put_checks(b, &v);
    sb_printf(b, ",\"order\":{\"first\":\"%s\",\"wait_ms\":%d}}", g_setup_order.first, g_setup_order.wait_ms);
    view_free(&v);
}

static int prune_config(char *err, size_t cap)
{
    ps5t_config c;
    config_get(&c);
    autoload_item keep[AUTOLOAD_MAX];
    int n = 0;
    for (int i = 0; i < c.autoload_count; i++) {
        char path[PS5T_PATH_MAX];
        if (payloads_file(c.autoload[i].id, path, sizeof(path)) == 0)
            keep[n++] = c.autoload[i];
    }
    return n == c.autoload_count ? 0 : autoload_save_list(keep, n, err, cap);
}

static int unwanted(const setup_view *v, const setup_choice *s, const char *name)
{
    return (s->fix_backpork && is_backpork(name)) || (s->fix_mounter && is_other(v, name));
}

static void stop_proc(int wanted, int pid, const char *name)
{
    if (wanted && pid > 1 && plat_proc_signal(pid, SIGTERM) != 0)
        log_msg("setup: %s could not be stopped", name);
}

static int drop_conflicts(job *j, const setup_view *v, const setup_choice *s, char *err, size_t cap)
{
    int quits = s->fix_mounter && v->other_pid && strcmp(v->other->id, KRAKEN_ID) == 0;
    if (quits && payloads_quit(j, v->other->id, err, cap) != 0)
        return -1;
    for (int i = 0; i < v->nlist; i++) {
        const bootlist_entry *e = &v->list[i];
        int drop = unwanted(v, s, base_of(e->line));
        for (int k = 0; s->fix_kstuff && k < v->nvariants && !drop; k++)
            drop = is_conflict(v, &v->variants[k]) && strcmp(v->variants[k].who.sha, e->sha) == 0;
        if (drop && bootlist_drop(e->dir, e->line, err, cap) != 0)
            return -1;
    }
    ps5t_config c;
    config_get(&c);
    autoload_item keep[AUTOLOAD_MAX];
    int n = 0;
    for (int i = 0; i < c.autoload_count; i++) {
        int drop = unwanted(v, s, c.autoload[i].id);
        for (int k = 0; s->fix_kstuff && k < v->nvariants && !drop; k++)
            drop = is_conflict(v, &v->variants[k]) && strcmp(v->variants[k].who.id, c.autoload[i].id) == 0 &&
                   strcmp(v->pick.id, c.autoload[i].id) != 0;
        if (!drop)
            keep[n++] = c.autoload[i];
    }
    if (n != c.autoload_count && autoload_save_list(keep, n, err, cap) != 0)
        return -1;
    stop_proc(s->fix_backpork, v->backpork_pid, "BackPork");
    stop_proc(s->fix_mounter && !quits, v->other_pid, v->other->name);
    return 0;
}

static int order_lists(char *err, size_t cap)
{
    ps5t_config c;
    config_get(&c);
    if (setup_order_items(c.autoload, c.autoload_count) && autoload_save_list(c.autoload, c.autoload_count, err, cap) != 0)
        return -1;
    char (*dirs)[PS5T_PATH_MAX] = calloc(BOOTLIST_MAX, sizeof(*dirs));
    int n = dirs ? autoload_dirs(dirs, BOOTLIST_MAX) : 0, rc = 0;
    for (int i = 0; i < n && rc == 0; i++) {
        char *text = NULL, path[PS5T_PATH_MAX];
        size_t len = 0;
        sbuf out;
        sb_init(&out);
        bootlist_path(dirs[i], path, sizeof(path));
        if (bootlist_read(dirs[i], &text, &len) == 0 && setup_order_text(text, &out))
            rc = bootlist_write(dirs[i], out.p, out.len, autoload_is_ours(path));
        sb_free(&out);
        free(text);
    }
    free(dirs);
    if (rc != 0)
        str_copy(err, cap, "error.io");
    return rc;
}

static int boot_gate(const setup_view *v, const setup_choice *s, char *err, size_t cap)
{
    char path[PS5T_PATH_MAX];
    if (!s->kstuff || !s->boot_kstuff || v->pick_listed || s->confirmed)
        return 0;
    if (payloads_file(v->pick.id, path, sizeof(path)) == 0)
        return guard_boot_check(path, err, cap);
    str_copy(err, cap, "error.kernel_unproven");
    return -1;
}

static int pick_source(const char *id, char *err, size_t cap)
{
    char text[96];
    int n = snprintf(text, sizeof(text), "{\"id\":\"%s\",\"picked\":true}", id);
    jval *o = json_parse(text, (size_t)n);
    int rc = o ? payloads_patch_source(o, err, cap) : -1;
    json_free(o);
    return rc;
}

static int apply(job *j, const setup_view *v, setup_choice *s, char *err, size_t cap)
{
    const setup_goal *g = setup_goal_find(s->goal);
    s->kstuff = s->kstuff && g->kstuff && v->pick.id[0] && !v->pick_own;
    s->smp = s->smp && g->smp;
    if (boot_gate(v, s, err, cap) != 0)
        return -1;
    if (s->smp && payloads_ensure(j, v->mounter->id, "", err, cap) != 0)
        return -1;
    if (s->kstuff && payloads_ensure(j, v->pick.id, "", err, cap) != 0)
        return -1;
    if (job_cancelled(j)) {
        str_copy(err, cap, "error.cancelled");
        return -1;
    }
    if (s->smp && s->bind && is_smp(v) && smp_bind_local(err, cap) != 0)
        return -1;
    if ((s->fix_kstuff || s->fix_backpork || s->fix_mounter) && drop_conflicts(j, v, s, err, cap) != 0)
        return -1;
    if (s->kstuff && pick_source(v->pick.id, err, cap) != 0)
        return -1;
    int boots = (s->kstuff && s->boot_kstuff != v->pick_listed) || (s->smp && s->boot_smp != v->smp_listed);
    if (boots && prune_config(err, cap) != 0)
        return -1;
    if (s->kstuff && s->boot_kstuff != v->pick_listed && autoload_set(j, v->pick.id, s->boot_kstuff, err, cap) != 0)
        return -1;
    if (s->smp && s->boot_smp != v->smp_listed && autoload_set(j, v->mounter->id, s->boot_smp, err, cap) != 0)
        return -1;
    if (s->smp && order_lists(err, cap) != 0)
        return -1;
    if (goal_write(s->goal) != 0) {
        str_copy(err, cap, "error.io");
        return -1;
    }
    smp_proxy_refresh();
    return 0;
}

static int setup_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    (void)res;
    setup_view *v = calloc(1, sizeof(*v));
    if (!v) {
        str_copy(err, cap, "error.out_of_memory");
        return -1;
    }
    view_load(v);
    int rc = apply(j, v, arg, err, cap);
    view_free(v);
    free(v);
    return rc;
}

int setup_apply_submit(const jval *o)
{
    const char *goal = json_str(o, "goal", "");
    if (!setup_goal_find(goal))
        return -2;
    setup_choice *s = calloc(1, sizeof(*s));
    if (!s)
        return -1;
    str_copy(s->goal, sizeof(s->goal), goal);
    s->kstuff = json_bool(o, "kstuff", 0);
    s->smp = json_bool(o, "smp", 0);
    s->boot_kstuff = json_bool(o, "boot_kstuff", 0);
    s->boot_smp = json_bool(o, "boot_smp", 0);
    s->bind = json_bool(o, "bind", 0);
    s->fix_kstuff = json_bool(o, "fix_kstuff", 0);
    s->fix_backpork = json_bool(o, "fix_backpork", 0);
    s->fix_mounter = json_bool(o, "fix_mounter", 0);
    s->confirmed = json_bool(o, "confirm", 0);
    return jobs_submit("payloads.setup", LANE_LOCAL, setup_job, s, free);
}
