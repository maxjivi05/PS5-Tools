#include "framegen_mods.h"
#include "games.h"
#include "payloads.h"
#include "../core/config.h"
#include "../core/json.h"
#include "../core/log.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

static const framegen_mod MODS[] = {
    {
        .id = "fgng-lsfg",
        .name = "FGNG + LSFG 4.0",
        .author = "Sword, bsk193",
        .repo = "Swordpdf/ps5-fgng",
        .url = "https://github.com/Swordpdf/ps5-fgng/blob/lsfg4/docs/LSFG4.md",
        .asset = "ps5-fg-ng-?.?.?-lsfg4.elf",
        .release = "v1.0.0",
        .proc = "ps5-fg-ng.elf",
        .base = 1,
        .pro = 1,
        .lossless = 1,
        .preferred = 1,
        .games = {{"PPSA38500", {"01.002.001"}}},
        .needs = {"framegen.need_pack", "framegen.need_4k", "framegen.need_motion", "framegen.need_data", "framegen.need_120"},
    },
    {
        .id = "fgng",
        .name = "FGNG",
        .author = "Sword, bsk193",
        .repo = "Swordpdf/ps5-fgng",
        .url = "https://github.com/Swordpdf/ps5-fgng",
        .asset = "ps5-fg-ng-?.?.?.elf",
        .release = "v1.0.0",
        .proc = "ps5-fg-ng.elf",
        .base = 1,
        .pro = 1,
        .games = {{"PPSA38500", {"01.002.001"}}},
        .needs = {"framegen.need_data", "framegen.need_120"},
    },
    {
        .id = "pbz-fg",
        .name = "PBZ-FG",
        .author = "newHeath",
        .repo = "newHeath/pbz-fg",
        .url = "https://github.com/newHeath/pbz-fg",
        .asset = "pbz-fg-v?.?.elf",
        .release = "v0.4",
        .proc = "ps5-fg-ng.elf",
        .base = 1,
        .pro = 0,
        .games = {{"PPSA34579", {"01.304.642"}}},
        .needs = {"framegen.need_data", "framegen.need_mode", "framegen.need_blur", "framegen.need_hdr", "framegen.need_120"},
    },
};
#define NMODS (int)(sizeof(MODS) / sizeof(MODS[0]))

static const char *const OTHER_PROCS[] = {"ps5-mvfg.elf", "auto-ps5-mvfg.elf", "FloridaPerf", "FloridaPerf-arm", "ViceTuner.elf"};

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_loaded;
static char g_last[32];

static const framegen_mod *mod_by_id(const char *id)
{
    for (int i = 0; i < NMODS; i++)
        if (strcmp(MODS[i].id, id) == 0)
            return &MODS[i];
    return NULL;
}

const framegen_mod *framegen_mods(int *count)
{
    *count = NMODS;
    return MODS;
}

static void record_path(char *out, size_t cap)
{
    config_path(out, cap, "framegen.json");
}

static void load_locked(void)
{
    if (g_loaded)
        return;
    g_loaded = 1;
    char path[PS5T_PATH_MAX], *text = NULL;
    size_t len = 0;
    record_path(path, sizeof(path));
    if (fs_read_all(path, &text, &len, 4096) != 0)
        return;
    jval *o = json_parse(text, len);
    free(text);
    if (plat_same_boot((int64_t)json_num(o, "boot", 0), plat_boot_time()) && mod_by_id(json_str(o, "mod", "")))
        str_copy(g_last, sizeof(g_last), json_str(o, "mod", ""));
    json_free(o);
}

static void last_started(char *out, size_t cap)
{
    pthread_mutex_lock(&g_lock);
    load_locked();
    str_copy(out, cap, g_last);
    pthread_mutex_unlock(&g_lock);
}

void framegen_mods_started(const char *id)
{
    if (!mod_by_id(id))
        return;
    pthread_mutex_lock(&g_lock);
    g_loaded = 1;
    str_copy(g_last, sizeof(g_last), id);
    int64_t boot = plat_boot_time();
    sbuf b;
    sb_init(&b);
    sb_printf(&b, "{\"boot\":%lld,\"mod\":", (long long)boot);
    sb_json_str(&b, id);
    sb_putc(&b, '}');
    char path[PS5T_PATH_MAX];
    record_path(path, sizeof(path));
    if (boot > 0 && (b.oom || fs_write_atomic(path, b.p, b.len, 0644) != 0))
        log_msg("framegen: start record not saved");
    sb_free(&b);
    pthread_mutex_unlock(&g_lock);
}

static const framegen_mod *owner_of(const char *proc, int *shared)
{
    const framegen_mod *only = NULL;
    int n = 0;
    for (int i = 0; i < NMODS; i++)
        if (strcmp(MODS[i].proc, proc) == 0) {
            only = &MODS[i];
            n++;
        }
    *shared = n > 1;
    if (n < 2)
        return only;
    char last[32];
    last_started(last, sizeof(last));
    const framegen_mod *m = mod_by_id(last);
    return m && strcmp(m->proc, proc) == 0 ? m : NULL;
}

int framegen_mods_owns(const char *id, const char *proc)
{
    const framegen_mod *m = mod_by_id(id);
    if (!m || strcmp(m->proc, proc) != 0)
        return 1;
    int shared;
    const framegen_mod *owner = owner_of(proc, &shared);
    return !owner || owner == m;
}

static int mods_active(const plat_proc *procs, int n, char *id, size_t cap)
{
    id[0] = 0;
    for (int i = 0; i < n; i++) {
        int shared;
        const framegen_mod *m = owner_of(procs[i].name, &shared);
        if (m)
            str_copy(id, cap, m->id);
        if (m || shared)
            return 1;
        for (size_t k = 0; k < sizeof(OTHER_PROCS) / sizeof(OTHER_PROCS[0]); k++)
            if (strcmp(procs[i].name, OTHER_PROCS[k]) == 0)
                return 1;
    }
    return 0;
}

static int mods_options(const char *title, framegen_option *out, int max)
{
    int n = 0;
    for (int i = 0; i < NMODS && n < max; i++) {
        const framegen_mod *m = &MODS[i];
        for (const framegen_mod_game *g = m->games; g->title; g++) {
            if (strcmp(g->title, title) != 0)
                continue;
            out[n++] = (framegen_option){.id = m->id, .name = m->name, .author = m->author, .url = m->url, .release = m->release,
                                         .versions = g->versions, .needs = m->needs, .base = m->base, .pro = m->pro,
                                         .lossless = m->lossless, .preferred = m->preferred};
            break;
        }
    }
    return n;
}

static int mods_start(const framegen_option *o, job *j, char *err, size_t cap)
{
    if (payloads_ensure(j, o->id, o->release, err, cap) != 0)
        return -1;
    return payloads_start(j, o->id, 0, err, cap);
}

int framegen_mods_gate(const char *id, char *err, size_t cap)
{
    const framegen_mod *m = mod_by_id(id);
    if (!m)
        return 0;
    str_copy(err, cap, "error.framegen_not_installed");
    for (const framegen_mod_game *g = m->games; g->title; g++)
        if (games_installed(g->title) && framegen_preflight(g->title, id, err, cap) == 0) {
            err[0] = 0;
            return 0;
        }
    return -1;
}

const framegen_provider framegen_mods_provider = {
    .id = "mods",
    .options = mods_options,
    .active = mods_active,
    .installed = payloads_installed,
    .start = mods_start,
    .stop_submit = payloads_stop_submit,
};
