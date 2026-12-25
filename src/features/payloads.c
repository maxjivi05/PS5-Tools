#include "payloads.h"
#include "bootlist.h"
#include "guard.h"
#include "framegen_mods.h"
#include "kraken.h"
#include "services.h"
#include "setup_rules.h"
#include "../core/arc.h"
#include "../core/changes.h"
#include "../core/config.h"
#include "../core/fspolicy.h"
#include "../core/i18n.h"
#include "../core/jobs.h"
#include "../core/log.h"
#include "../core/sha256.h"
#include "../core/vfs.h"
#include "../net/https.h"
#include "../platform/platform.h"
#include "github.h"
#include "pldmgr.h"
#include "source_link.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define MAX_SOURCES 32
#define MAX_PROCS 4
#define MAX_PORTS 4
#define PROC_NAME_MAX 20
#define NOTES_MAX 4000
#define PROC_SCAN_MAX 2048
#define STOP_POLLS 30
#define STOP_POLL_MS 50
#define QUIT_POLLS 400
#define CONFIG_MAX_BYTES 65536
#define CONFIG_MAX_KEYS 64
#define CONFIG_KEY_MAX 64
#define SELF_ID "ps5-tools"
#define NOTF_ID "kstuff-ng-notf"
#define NOTF_OLD_URL "https://raw.githubusercontent.com/MotoSquid/PS5-Kraken-Jailbreak/"
#define NOTF_OLD_SHA "08a2591cfd2608186508646c9c4d0b3a38d36d8554cb71a3e0887d2cced42e04"
#define AUTOLOAD_DIR "/data/ps5_autoloader"
#define PAYLOAD_MAX_BYTES (512ull << 20)
#define PAYLOAD_MAX_ENTRIES 20000
#define DOWNLOAD_TIMEOUT_S 3600L
#define ACTIONS_MAX_PAGES 5
#define KLOAD_MAX 16
#define AUTOLOAD_WAIT_MS 30000
#define KERNEL_WAIT_MS 3000

typedef struct {
    char version[64];
    char sha256[65];
    int64_t size;
    int64_t installed;
    char file[64];
    char name[128];
} pl_version;

typedef struct {
    char id[32];
    char name[64];
    char group[32];
    int active;
    char type[8];
    char kind[8];
    char repo[128];
    char branch[64];
    char artifact[64];
    char asset[96];
    char member[96];
    char dest[256];
    char url[512];
    int prerelease;
    int experimental;
    int auto_update;
    int pinned;
    int kernel;
    char role[8];
    char procs[MAX_PROCS][PROC_NAME_MAX];
    int nprocs;
    int ports[MAX_PORTS];
    int nports;
    int web_port;
    char web_path[64];
    char config[256];
    int has_role;
    int has_web;
    pl_version current;
    pl_version previous;
    char latest[64];
    char latest_url[1024];
    char latest_digest[80];
    char latest_name[128];
    char latest_date[24];
    int latest_actions;
    int64_t latest_size;
    int64_t checked;
    char check_error[64];
} pl_source;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cond = PTHREAD_COND_INITIALIZER;
static pl_source g_src[MAX_SOURCES];
static int g_nsrc;
static int g_elfldr_up;
static pthread_t g_mon;
static int g_mon_running;
static int64_t g_autoload_written;
static int g_restart_console;
static int g_restart_self;
static int64_t g_next_auto;
static int64_t g_last_auto_wall;
static int g_self_auto_updated;
static int (*g_restart_hook)(void);
static pthread_mutex_t g_kload_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_kload[KLOAD_MAX][32];
static int g_nkload;
static int g_kload_loaded;

typedef struct {
    char id[32];
    char text[NOTES_MAX + 1];
} pl_notes;

static pl_notes g_notes[MAX_SOURCES];

static void dir_for(const char *id, char *out, size_t cap)
{
    snprintf(out, cap, "%s/payloads/%s", ps5t_data_dir(), id);
}

static int valid_id(const char *s)
{
    if (!s || !s[0] || strlen(s) >= 32)
        return 0;
    for (const char *p = s; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_'))
            return 0;
    return 1;
}

static int has_word(const char *s, const char *w)
{
    size_t wl = strlen(w);
    for (; s && *s; s++)
        if (strncasecmp(s, w, wl) == 0)
            return 1;
    return 0;
}

static const char *kernel_family(const char *s)
{
    if (has_word(s, "kstuff"))
        return "kstuff";
    if (has_word(s, "etahen"))
        return "etahen";
    return NULL;
}

static int looks_kernel(const pl_source *s)
{
    const char *f[] = {s->id, s->name, s->repo, s->asset, s->member};
    for (size_t i = 0; i < sizeof(f) / sizeof(f[0]); i++)
        if (kernel_family(f[i]))
            return 1;
    return 0;
}

static const char *role_norm(const char *r)
{
    static const char *const roles[] = {"kernel", "daemon", "oneshot", "files"};
    for (size_t i = 0; i < sizeof(roles) / sizeof(roles[0]); i++)
        if (r && strcmp(r, roles[i]) == 0)
            return roles[i];
    return NULL;
}

static int is_role(const pl_source *s, const char *r)
{
    return strcmp(s->role, r) == 0;
}

static void settle_role(pl_source *s)
{
    if (strcmp(s->kind, "files") == 0)
        str_copy(s->role, sizeof(s->role), "files");
    else if (!s->role[0])
        str_copy(s->role, sizeof(s->role), s->kernel || looks_kernel(s) ? "kernel" : "oneshot");
    s->kernel = s->kernel || is_role(s, "kernel") || looks_kernel(s);
}

static int valid_proc(const char *s)
{
    size_t n = s ? strlen(s) : 0;
    if (n == 0 || n >= PROC_NAME_MAX || strcmp(s, ".") == 0 || strcmp(s, "..") == 0)
        return 0;
    for (const char *p = s; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-' ||
              *p == '_' || *p == '.'))
            return 0;
    return 1;
}

static int config_policy(const char *path, char *norm, size_t cap)
{
    if (!path || path[0] != '/' || strstr(path, "..") || vfs_normalize("/", path, norm, cap) != 0)
        return -1;
    if (strcmp(norm, "/") == 0 || !fsp_may_write(norm) || vfs_is_private(norm))
        return -1;
    return 0;
}

static uint64_t space_margin(const char *norm)
{
    static const char *const sys[] = {"/data", "/user", "/system_data", "/original_user"};
    for (size_t i = 0; i < sizeof(sys) / sizeof(sys[0]); i++) {
        size_t l = strlen(sys[i]);
        if (strncmp(norm, sys[i], l) == 0 && (norm[l] == 0 || norm[l] == '/'))
            return 512ull << 20;
    }
    return 16ull << 20;
}

static int dest_target_ok(const char *norm)
{
    return strcmp(norm, "/") != 0 && fsp_may_write(norm) && fsp_drive_mounted(norm) && !fsp_app_data(norm) &&
           !vfs_is_private(norm);
}

static int dest_policy(const char *dest, char *norm, size_t cap)
{
    if (!dest || dest[0] != '/' || strstr(dest, "..") || vfs_normalize("/", dest, norm, cap) != 0)
        return -1;
    char parent[PS5T_PATH_MAX];
    str_copy(parent, sizeof(parent), norm);
    char *slash = strrchr(parent, '/');
    if (!slash)
        return -1;
    int glob = strpbrk(slash + 1, "*?[") != NULL;
    *slash = 0;
    if (!parent[0])
        str_copy(parent, sizeof(parent), "/");
    if (strpbrk(parent, "*?["))
        return -1;
    if (!dest_target_ok(norm) || (glob && !dest_target_ok(parent)))
        return -1;
    return 0;
}

static pl_source *add_default(pl_source *list, int *n, const char *id, const char *name, const char *type,
                              const char *repo, const char *asset, int pre)
{
    if (*n >= MAX_SOURCES)
        return NULL;
    pl_source *s = &list[(*n)++];
    memset(s, 0, sizeof(*s));
    str_copy(s->id, sizeof(s->id), id);
    str_copy(s->name, sizeof(s->name), name);
    str_copy(s->type, sizeof(s->type), type);
    str_copy(s->kind, sizeof(s->kind), "payload");
    str_copy(s->repo, sizeof(s->repo), repo);
    str_copy(s->asset, sizeof(s->asset), asset);
    str_copy(s->member, sizeof(s->member), "*.elf");
    str_copy(s->artifact, sizeof(s->artifact), "Payload");
    s->prerelease = pre;
    s->kernel = looks_kernel(s);
    settle_role(s);
    return s;
}

static int valid_web_path(const char *p)
{
    size_t n = strlen(p);
    if (n == 0)
        return 1;
    if (p[0] != '/' || n >= 64)
        return 0;
    for (const char *c = p; *c; c++)
        if ((unsigned char)*c <= 0x20 || (unsigned char)*c >= 0x7f || strchr("\"'<>\\`", *c))
            return 0;
    return 1;
}

static void set_web(pl_source *s, int port)
{
    if (!s)
        return;
    s->web_port = port;
    str_copy(s->web_path, sizeof(s->web_path), "/");
}

static void set_runtime(pl_source *s, const char *role, const char *proc, int port)
{
    if (!s)
        return;
    str_copy(s->role, sizeof(s->role), role);
    s->nprocs = 0;
    s->nports = 0;
    if (proc)
        str_copy(s->procs[s->nprocs++], PROC_NAME_MAX, proc);
    if (port > 0)
        s->ports[s->nports++] = port;
    settle_role(s);
}

static int build_defaults(pl_source *list)
{
    int n = 0;
    pl_source *s;
    s = add_default(list, &n, "kstuff-ng", "Kstuff NG (EchoStretch)", "github", "EchoStretch/kstuff-ng", "kstuff.elf", 0);
    if (s) {
        str_copy(s->member, sizeof(s->member), "kstuff*.elf");
        str_copy(s->group, sizeof(s->group), "kstuff");
    }
    s = add_default(list, &n, "kstuff-ng-p2k", "Kstuff NG p2k (Pharaoh2k)", "github", "Pharaoh2k/kstuff-ng-p2k", "kstuff-ng-p2k*.elf", 0);
    if (s) {
        str_copy(s->member, sizeof(s->member), "kstuff*.elf");
        str_copy(s->group, sizeof(s->group), "kstuff");
    }
    s = add_default(list, &n, "kstuff", "kstuff-lite (EchoStretch)", "github", "EchoStretch/kstuff-lite", "kstuff*", 0);
    if (s) {
        str_copy(s->member, sizeof(s->member), "kstuff*.elf");
        str_copy(s->group, sizeof(s->group), "kstuff");
    }
    s = add_default(list, &n, "kstuff-dr", "kstuff-lite dr (drakmor)", "github", "drakmor/kstuff-lite", "kstuff*.elf", 1);
    if (s)
        str_copy(s->group, sizeof(s->group), "kstuff");
    s = add_default(list, &n, NOTF_ID, "Kstuff NG no-TF for 14.00/14.10 (test build)", "github", "maxjivi05/kstuff-ng", "kstuff-14x*.elf", 1);
    if (s)
        str_copy(s->group, sizeof(s->group), "kstuff");
    s = add_default(list, &n, "etahen", "etaHEN", "github", "etaHEN/etaHEN", "etaHEN*.bin", 0);
    if (s)
        str_copy(s->member, sizeof(s->member), "etaHEN*.bin");
    s = add_default(list, &n, "y2jb-autoloader", "Y2JB autoloader", "github", "itsPLK/ps5-y2jb-autoloader", "download0.dat", 0);
    if (s) {
        str_copy(s->kind, sizeof(s->kind), "files");
        str_copy(s->member, sizeof(s->member), "download0.dat");
        str_copy(s->dest, sizeof(s->dest), "/user/download/PPSA0165*");
        settle_role(s);
    }
    s = add_default(list, &n, SELF_ID, "PS5-Tools", "github", "maxjivi05/PS5-Tools", "ps5-tools.elf", 0);
    if (s)
        s->auto_update = 1;
    set_runtime(s, "daemon", "ps5-tools.elf", 0);
    s = add_default(list, &n, "elfldr", "ELF loader (ps5-payload-dev)", "github", "ps5-payload-dev/elfldr", "elfldr-ps5.elf", 0);
    set_runtime(s, "daemon", "elfldr.elf", 9021);
    s = add_default(list, &n, "websrv", "websrv (ps5-payload-dev)", "github", "ps5-payload-dev/websrv", "websrv-ps5.elf", 0);
    set_runtime(s, "daemon", "websrv.elf", 8080);
    set_web(s, 8080);
    s = add_default(list, &n, "ftpsrv", "ftpsrv (ps5-payload-dev)", "github", "ps5-payload-dev/ftpsrv", "ftpsrv-ps5.elf", 0);
    set_runtime(s, "daemon", "ftpsrv.elf", 2121);
    s = add_default(list, &n, "klogsrv", "klogsrv (ps5-payload-dev)", "github", "ps5-payload-dev/klogsrv", "klogsrv-ps5.elf", 0);
    set_runtime(s, "daemon", "klogsrv.elf", 3232);
    s = add_default(list, &n, "shsrv", "shsrv (ps5-payload-dev)", "github", "ps5-payload-dev/shsrv", "shsrv-ps5.elf", 0);
    set_runtime(s, "daemon", "shsrv.elf", 2323);
    s = add_default(list, &n, "gdbsrv", "gdbsrv (ps5-payload-dev)", "github", "ps5-payload-dev/gdbsrv", "gdbsrv-ps5.elf", 0);
    set_runtime(s, "daemon", "gdbsrv.elf", 2159);
    s = add_default(list, &n, "pldmgr", "PS5 Payload Manager (itsPLK)", "github", "itsPLK/ps5-payload-manager", "pldmgr*.elf", 0);
    set_runtime(s, "daemon", PLDMGR_ELF, 8084);
    set_web(s, 8084);
    s = add_default(list, &n, "shadowmountplus", "ShadowMountPlus (drakmor)", "github", "drakmor/ShadowMountPlus",
                    "shadowmountplus.elf", 0);
    set_runtime(s, "daemon", "shadowmountplus.elf", 10101);
    s = add_default(list, &n, KRAKEN_ID, "Kraken Mount (quer3q)", "github", "quer3q/kraken-mount", "kraken-mount.elf", 0);
    set_runtime(s, "daemon", "kraken-mount.elf", KRAKEN_PORT);
    set_web(s, KRAKEN_PORT);
    add_default(list, &n, "webkit-autoloader", "WebKit Autoloader (itsPLK)", "github", "itsPLK/ps5-webkit-autoloader",
                "webkit-autoloader-installer*.elf", 0);
    int mods = 0;
    const framegen_mod *mod = framegen_mods(&mods);
    for (int i = 0; i < mods; i++)
        set_runtime(add_default(list, &n, mod[i].id, mod[i].name, "github", mod[i].repo, mod[i].asset, 0), "daemon", mod[i].proc, 0);
    return n;
}

static void defaults_locked(void)
{
    g_nsrc = build_defaults(g_src);
}

static const char *const g_legacy_defaults[] = {"kstuff", "kstuff-ci", "kstuff-dr", "kstuff-dr-ci", "etahen", "y2jb-autoloader", SELF_ID};

static int id_in(const char *id, char (*ids)[32], int n)
{
    for (int i = 0; i < n; i++)
        if (strcmp(ids[i], id) == 0)
            return 1;
    return 0;
}

static int catalog_read(char (*ids)[32], int max)
{
    char path[PS5T_PATH_MAX];
    config_path(path, sizeof(path), "payloads-catalog.json");
    char *text = NULL;
    size_t len = 0;
    if (fs_read_all(path, &text, &len, 65536) != 0)
        return -1;
    jval *arr = json_parse(text, len);
    free(text);
    int n = 0;
    for (jval *it = arr && arr->t == J_ARR ? arr->child : NULL; it && n < max; it = it->next)
        if (it->t == J_STR && valid_id(it->s))
            str_copy(ids[n++], 32, it->s);
    int ok = arr && arr->t == J_ARR;
    json_free(arr);
    return ok ? n : -1;
}

static void catalog_write(const pl_source *defs, int n)
{
    sbuf b;
    sb_init(&b);
    sb_putc(&b, '[');
    for (int i = 0; i < n; i++) {
        if (i)
            sb_putc(&b, ',');
        sb_json_str(&b, defs[i].id);
    }
    sb_putc(&b, ']');
    char path[PS5T_PATH_MAX];
    config_path(path, sizeof(path), "payloads-catalog.json");
    if (b.oom || fs_write_atomic(path, b.p, b.len, 0644) != 0)
        log_msg("payloads: catalog record not saved");
    sb_free(&b);
}

static int has_port(const pl_source *s, int port)
{
    for (int i = 0; i < s->nports; i++)
        if (s->ports[i] == port)
            return 1;
    return 0;
}

static void copy_web(pl_source *d, const pl_source *from)
{
    d->web_port = from->web_port;
    str_copy(d->web_path, sizeof(d->web_path), from->web_path);
}

static void copy_runtime(pl_source *d, const pl_source *from)
{
    str_copy(d->role, sizeof(d->role), from->role);
    memcpy(d->procs, from->procs, sizeof(d->procs));
    d->nprocs = from->nprocs;
    memcpy(d->ports, from->ports, sizeof(d->ports));
    d->nports = from->nports;
    if (!d->web_port)
        copy_web(d, from);
    if (!d->config[0])
        str_copy(d->config, sizeof(d->config), from->config);
    settle_role(d);
}

static int retire_locked(void)
{
    static const char *const retired[][2] = {{"kstuff-ci", "EchoStretch/kstuff-lite"}, {"kstuff-dr-ci", "drakmor/kstuff-lite"}};
    int changed = 0;
    for (int i = 0; i < g_nsrc; i++) {
        pl_source *s = &g_src[i];
        for (size_t k = 0; k < sizeof(retired) / sizeof(retired[0]); k++) {
            if (strcmp(s->id, retired[k][0]) != 0 || strcmp(s->repo, retired[k][1]) != 0 || strcmp(s->type, "actions") != 0)
                continue;
            if (s->current.file[0]) {
                if (!s->group[0]) {
                    str_copy(s->group, sizeof(s->group), "kstuff");
                    changed = 1;
                }
                continue;
            }
            memmove(&g_src[i], &g_src[i + 1], (size_t)(g_nsrc - i - 1) * sizeof(pl_source));
            g_nsrc--;
            i--;
            changed = 1;
            break;
        }
    }
    return changed;
}

static int moved_locked(const pl_source *defs, int nd)
{
    int changed = 0;
    for (int i = 0; i < g_nsrc; i++)
        for (int k = 0; k < nd; k++) {
            pl_source *s = &g_src[i];
            if (strcmp(s->id, NOTF_ID) != 0 || strcmp(defs[k].id, NOTF_ID) != 0 || strcmp(s->type, "url") != 0 ||
                strncmp(s->url, NOTF_OLD_URL, strlen(NOTF_OLD_URL)) != 0)
                continue;
            str_copy(s->type, sizeof(s->type), defs[k].type);
            str_copy(s->repo, sizeof(s->repo), defs[k].repo);
            str_copy(s->asset, sizeof(s->asset), defs[k].asset);
            s->prerelease = defs[k].prerelease;
            s->url[0] = 0;
            changed = 1;
        }
    return changed;
}

static int merge_defaults_locked(int saved)
{
    pl_source *defs = calloc(MAX_SOURCES, sizeof(pl_source));
    char (*seen)[32] = calloc(MAX_SOURCES * 2, 32);
    if (!defs || !seen) {
        free(defs);
        free(seen);
        return 0;
    }
    int nd = build_defaults(defs);
    int ns = catalog_read(seen, MAX_SOURCES * 2);
    if (ns < 0) {
        ns = 0;
        if (saved)
            for (size_t i = 0; i < sizeof(g_legacy_defaults) / sizeof(g_legacy_defaults[0]); i++)
                str_copy(seen[ns++], 32, g_legacy_defaults[i]);
    }
    int changed = moved_locked(defs, nd);
    for (int k = 0; k < nd; k++) {
        int found = 0;
        for (int i = 0; i < g_nsrc; i++) {
            if (strcmp(g_src[i].id, defs[k].id) != 0)
                continue;
            found = 1;
            if (!g_src[i].group[0] && defs[k].group[0] && strcmp(g_src[i].repo, defs[k].repo) == 0) {
                str_copy(g_src[i].group, sizeof(g_src[i].group), defs[k].group);
                changed = 1;
            }
            if (!g_src[i].has_role && strcmp(g_src[i].repo, defs[k].repo) == 0 && strcmp(g_src[i].kind, defs[k].kind) == 0) {
                copy_runtime(&g_src[i], &defs[k]);
                changed = 1;
            }
            if (!g_src[i].web_port && defs[k].web_port && strcmp(g_src[i].repo, defs[k].repo) == 0 && has_port(&g_src[i], defs[k].web_port)) {
                copy_web(&g_src[i], &defs[k]);
                changed = 1;
            }
        }
        if (!found && !id_in(defs[k].id, seen, ns) && g_nsrc < MAX_SOURCES) {
            g_src[g_nsrc++] = defs[k];
            changed = 1;
        }
    }
    catalog_write(defs, nd);
    free(defs);
    free(seen);
    return retire_locked() || changed;
}

static void version_from_json(pl_version *v, const jval *o)
{
    memset(v, 0, sizeof(*v));
    if (!o)
        return;
    str_copy(v->version, sizeof(v->version), json_str(o, "version", ""));
    str_copy(v->sha256, sizeof(v->sha256), json_str(o, "sha256", ""));
    str_copy(v->file, sizeof(v->file), json_str(o, "file", ""));
    str_copy(v->name, sizeof(v->name), json_str(o, "name", ""));
    v->size = (int64_t)json_int(o, "size", 0, 0, INT64_MAX);
    v->installed = (int64_t)json_int(o, "installed", 0, 0, INT64_MAX);
}

static void version_to_json(sbuf *b, const pl_version *v)
{
    if (!v->file[0]) {
        sb_puts(b, "null");
        return;
    }
    sb_puts(b, "{\"version\":");
    sb_json_str(b, v->version);
    sb_puts(b, ",\"sha256\":");
    sb_json_str(b, v->sha256);
    sb_puts(b, ",\"file\":");
    sb_json_str(b, v->file);
    sb_puts(b, ",\"name\":");
    sb_json_str(b, v->name);
    sb_printf(b, ",\"size\":%lld,\"installed\":%lld}", (long long)v->size, (long long)v->installed);
}

static int save_meta(const char *id, const pl_version *cur, const pl_version *prev, int pinned);

static int version_present(const char *dir, const pl_version *v)
{
    if (!v->file[0])
        return 1;
    if (strchr(v->file, '/') || strcmp(v->file, "..") == 0)
        return 0;
    char path[PS5T_PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", dir, v->file);
    return fs_is_file(path);
}

static void load_meta_locked(pl_source *s)
{
    char dir[PS5T_PATH_MAX], path[PS5T_PATH_MAX];
    dir_for(s->id, dir, sizeof(dir));
    snprintf(path, sizeof(path), "%s/meta.json", dir);
    char *text = NULL;
    size_t len = 0;
    memset(&s->current, 0, sizeof(s->current));
    memset(&s->previous, 0, sizeof(s->previous));
    s->pinned = 0;
    if (fs_read_all(path, &text, &len, 65536) != 0)
        return;
    jval *o = json_parse(text, len);
    free(text);
    version_from_json(&s->current, json_get(o, "current"));
    version_from_json(&s->previous, json_get(o, "previous"));
    s->pinned = json_bool(o, "pinned", 0);
    json_free(o);
    int fixed = 0;
    if (!version_present(dir, &s->current)) {
        log_msg("payloads: %s current file %s missing, cleared", s->id, s->current.file);
        memset(&s->current, 0, sizeof(s->current));
        fixed = 1;
    }
    if (!version_present(dir, &s->previous) || (s->previous.file[0] && strcmp(s->previous.file, s->current.file) == 0)) {
        memset(&s->previous, 0, sizeof(s->previous));
        fixed = 1;
    }
    if (fixed && save_meta(s->id, &s->current, &s->previous, s->pinned) != 0)
        log_msg("payloads: %s meta repair not saved", s->id);
}

static int save_meta(const char *id, const pl_version *cur, const pl_version *prev, int pinned)
{
    sbuf b;
    sb_init(&b);
    sb_puts(&b, "{\"current\":");
    version_to_json(&b, cur);
    sb_puts(&b, ",\"previous\":");
    version_to_json(&b, prev);
    sb_printf(&b, ",\"pinned\":%s}", pinned ? "true" : "false");
    char path[PS5T_PATH_MAX];
    dir_for(id, path, sizeof(path));
    fs_mkdirs(path, 0755);
    strncat(path, "/meta.json", sizeof(path) - strlen(path) - 1);
    int rc = b.oom ? -1 : fs_write_atomic(path, b.p, b.len, 0644);
    sb_free(&b);
    return rc;
}

static void family_of(const pl_source *s, char *out, size_t cap)
{
    out[0] = 0;
    if (!s->kernel)
        return;
    const char *f[] = {s->id, s->repo, s->asset, s->member, s->name};
    for (size_t i = 0; i < sizeof(f) / sizeof(f[0]); i++) {
        const char *k = kernel_family(f[i]);
        if (k) {
            str_copy(out, cap, k);
            return;
        }
    }
    str_copy(out, cap, s->id);
}

static int kload_seen(const char *family);
static int source_pids(const pl_source *s, int *pids, int max);
static void launch_id(const char *id_or_file, char id[32]);
static int get_source(const char *id, pl_source *out);

static int proc_matches(const pl_source *s, const char *name)
{
    for (int i = 0; i < s->nprocs; i++)
        if (strcmp(s->procs[i], name) == 0)
            return framegen_mods_owns(s->id, name);
    return 0;
}

static const char *notes_for_locked(const char *id)
{
    for (int i = 0; i < MAX_SOURCES; i++)
        if (g_notes[i].id[0] && strcmp(g_notes[i].id, id) == 0)
            return g_notes[i].text;
    return "";
}

static void runtime_json(sbuf *b, const pl_source *s)
{
    sb_puts(b, ",\"role\":");
    sb_json_str(b, s->role);
    sb_puts(b, ",\"procs\":[");
    for (int i = 0; i < s->nprocs; i++) {
        if (i)
            sb_putc(b, ',');
        sb_json_str(b, s->procs[i]);
    }
    sb_puts(b, "],\"ports\":[");
    for (int i = 0; i < s->nports; i++)
        sb_printf(b, "%s%d", i ? "," : "", s->ports[i]);
    sb_printf(b, "],\"web_port\":%d,\"web_path\":", s->web_port);
    sb_json_str(b, s->web_path[0] ? s->web_path : "/");
    sb_puts(b, ",\"config\":");
    sb_json_str(b, s->config);
}

static int stoppable(const pl_source *s)
{
    static const char *const held[] = {SELF_ID, "elfldr", "pldmgr", "shadowmountplus"};
    if (!is_role(s, "daemon") || s->kernel || s->nprocs == 0)
        return 0;
    for (size_t i = 0; i < sizeof(held) / sizeof(held[0]); i++)
        if (strcmp(s->id, held[i]) == 0)
            return 0;
    return 1;
}

#define CONSOLE_CACHE 64
#define CONSOLE_SCAN_MAX (64 * 1024 * 1024)

typedef struct {
    char path[PS5T_PATH_MAX];
    int64_t size;
    int64_t mtime;
    char token[64];
    char version[48];
    char product[64];
    char sha[65];
} console_copy;

static console_copy g_ccache[CONSOLE_CACHE];
static int g_cnext;
static pthread_mutex_t g_clock = PTHREAD_MUTEX_INITIALIZER;

static int elf_name_matches(const pl_source *s, const char *name)
{
    if (!str_ends_with(name, ".elf"))
        return 0;
    if (proc_matches(s, name))
        return 1;
    const char *pat = s->member[0] && s->member[0] != '*' ? s->member : s->asset;
    return pat[0] && strchr(pat, '*') != pat && glob_match(pat, name);
}

static void name_token(const char *path, char *out, size_t cap)
{
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    const char *end = strrchr(base, '.');
    size_t n = 0;
    for (const char *p = base; *p && p != end && n + 1 < cap; p++)
        if (isalnum((unsigned char)*p))
            out[n++] = (char)tolower((unsigned char)*p);
    out[n] = 0;
}

static int version_after_token(const char *str, size_t len, const char *token, char *out, size_t cap, char *prod, size_t pcap)
{
    size_t tl = strlen(token);
    for (size_t i = 0; i < len; i++) {
        size_t k = 0, j = i;
        while (j < len && k < tl) {
            unsigned char c = (unsigned char)str[j];
            if (isalnum(c)) {
                if (tolower(c) != token[k])
                    break;
                k++;
            } else if (k == 0 || !(c == ' ' || c == '-' || c == '_' || c == '.')) {
                break;
            }
            j++;
        }
        if (k != tl)
            continue;
        size_t pn = 0;
        for (size_t q = 0; q < tl && pn + 1 < pcap; q++)
            prod[pn++] = token[q];
        prod[pn] = 0;
        for (int words = 0; words < 3; words++) {
            while (j < len && (str[j] == ' ' || str[j] == '-' || str[j] == '_' || str[j] == ':'))
                j++;
            size_t w = j;
            while (w < len && isalpha((unsigned char)str[w]))
                w++;
            if (w == j || w - j > 10 || w >= len || (str[w] != ' ' && str[w] != '-') || words == 2)
                break;
            for (size_t q = j; q < w && pn + 1 < pcap; q++)
                prod[pn++] = (char)tolower((unsigned char)str[q]);
            prod[pn] = 0;
            j = w;
        }
        if (j < len && (str[j] == 'v' || str[j] == 'V'))
            j++;
        if (j >= len || !isdigit((unsigned char)str[j]))
            continue;
        size_t start = j;
        int dots = 0;
        while (j < len && (isdigit((unsigned char)str[j]) || str[j] == '.')) {
            if (str[j] == '.')
                dots++;
            j++;
        }
        if (!dots)
            continue;
        while (j < len && (isalnum((unsigned char)str[j]) || str[j] == '-' || str[j] == '.' || str[j] == '_'))
            j++;
        size_t n = j - start;
        if (n >= cap)
            n = cap - 1;
        memcpy(out, str + start, n);
        out[n] = 0;
        return 0;
    }
    return -1;
}

static void scan_version(const char *path, const char *token, char *out, size_t cap, char *prod, size_t pcap)
{
    out[0] = 0;
    prod[0] = 0;
    if (!token[0])
        return;
    FILE *f = fopen(path, "rb");
    if (!f)
        return;
    char buf[65536], run[512];
    size_t rl = 0;
    size_t n;
    int done = 0;
    while (!done && (n = fread(buf, 1, sizeof(buf), f)) > 0) {
        for (size_t i = 0; i < n && !done; i++) {
            unsigned char c = (unsigned char)buf[i];
            if (c >= 0x20 && c < 0x7f && rl + 1 < sizeof(run)) {
                run[rl++] = (char)c;
                continue;
            }
            if (rl >= 6 && version_after_token(run, rl, token, out, cap, prod, pcap) == 0)
                done = 1;
            rl = 0;
        }
    }
    if (!done && rl >= 6)
        version_after_token(run, rl, token, out, cap, prod, pcap);
    fclose(f);
}

static void cached_version(const char *path, int64_t size, int64_t mtime, const char *token, char *out, size_t cap, char *prod,
                           size_t pcap)
{
    pthread_mutex_lock(&g_clock);
    for (int i = 0; i < CONSOLE_CACHE; i++) {
        console_copy *c = &g_ccache[i];
        if (c->path[0] && strcmp(c->path, path) == 0 && c->size == size && c->mtime == mtime && strcmp(c->token, token) == 0) {
            str_copy(out, cap, c->version);
            str_copy(prod, pcap, c->product);
            pthread_mutex_unlock(&g_clock);
            return;
        }
    }
    pthread_mutex_unlock(&g_clock);
    char ver[48], pr[64], sha[65] = "";
    scan_version(path, token, ver, sizeof(ver), pr, sizeof(pr));
    if (sha256_file_hex(path, sha) != 0)
        sha[0] = 0;
    pthread_mutex_lock(&g_clock);
    console_copy *c = &g_ccache[g_cnext];
    g_cnext = (g_cnext + 1) % CONSOLE_CACHE;
    str_copy(c->path, sizeof(c->path), path);
    c->size = size;
    c->mtime = mtime;
    str_copy(c->token, sizeof(c->token), token);
    str_copy(c->version, sizeof(c->version), ver);
    str_copy(c->product, sizeof(c->product), pr);
    str_copy(c->sha, sizeof(c->sha), sha);
    pthread_mutex_unlock(&g_clock);
    str_copy(out, cap, ver);
    str_copy(prod, pcap, pr);
}

static int console_sha(const char *path, char out[65])
{
    char real[PS5T_PATH_MAX];
    ps5t_path(real, sizeof(real), "%s", path);
    struct stat st;
    out[0] = 0;
    if (stat(real, &st) != 0)
        return -1;
    pthread_mutex_lock(&g_clock);
    for (int i = 0; i < CONSOLE_CACHE; i++) {
        console_copy *c = &g_ccache[i];
        if (c->path[0] && strcmp(c->path, real) == 0 && c->size == (int64_t)st.st_size && c->mtime == (int64_t)st.st_mtime &&
            c->sha[0]) {
            str_copy(out, 65, c->sha);
            break;
        }
    }
    pthread_mutex_unlock(&g_clock);
    if (out[0])
        return 0;
    return sha256_file_hex(real, out);
}

static int find_in_dir(const pl_source *s, const char *dir, int depth, char *path, size_t pcap)
{
    char real[PS5T_PATH_MAX];
    ps5t_path(real, sizeof(real), "%s", dir);
    DIR *d = opendir(real);
    if (!d)
        return -1;
    struct dirent *de;
    int found = -1;
    while (found != 0 && (de = readdir(d))) {
        if (de->d_name[0] == '.')
            continue;
        char sub[PS5T_PATH_MAX];
        snprintf(sub, sizeof(sub), "%s/%s", dir, de->d_name);
        char rs[PS5T_PATH_MAX];
        ps5t_path(rs, sizeof(rs), "%s", sub);
        struct stat st;
        if (lstat(rs, &st) != 0)
            continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth > 0 && find_in_dir(s, sub, depth - 1, path, pcap) == 0)
                found = 0;
        } else if (S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= CONSOLE_SCAN_MAX && elf_name_matches(s, de->d_name)) {
            str_copy(path, pcap, sub);
            found = 0;
        }
    }
    closedir(d);
    return found;
}

static int console_copy_of(const pl_source *s, char *path, size_t pcap, char *ver, size_t vcap, char *prod, size_t prcap)
{
    static const char *const dirs[] = {"/data/OnionHEN", "/data/etaHEN/payloads", "/data/payloads", "/data/pldmgr/payloads/local",
                                       "/data/ps5_autoloader", "/mnt/usb0/ps5_autoloader", "/mnt/usb1/ps5_autoloader"};
    ver[0] = 0;
    prod[0] = 0;
    if (strcmp(s->kind, "files") == 0 || strcmp(s->id, SELF_ID) == 0)
        return -1;
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        if (find_in_dir(s, dirs[i], 1, path, pcap) != 0)
            continue;
        char real[PS5T_PATH_MAX], token[64];
        ps5t_path(real, sizeof(real), "%s", path);
        struct stat st;
        if (stat(real, &st) != 0)
            continue;
        name_token(path, token, sizeof(token));
        cached_version(real, (int64_t)st.st_size, (int64_t)st.st_mtime, token, ver, vcap, prod, prcap);
        if (!ver[0] && s->repo[0]) {
            name_token(s->repo, token, sizeof(token));
            cached_version(real, (int64_t)st.st_size, (int64_t)st.st_mtime, token, ver, vcap, prod, prcap);
        }
        return 0;
    }
    return -1;
}

typedef struct {
    int found;
    int score;
    int shown;
    int loader;
    char path[PS5T_PATH_MAX];
    char version[48];
    char product[64];
} console_info;

#define FLAVOR_MAX 8

static int flavors_of(const char *v, char (*out)[16])
{
    static const char *const generic[] = {"test", "beta", "alpha", "rc", "pre", "stable", "release", "dev", "build",
                                          "preview", "final", "nightly", "hotfix", "fix", "rev"};
    int n = 0;
    for (const char *p = v; p && *p && n < FLAVOR_MAX;) {
        if (!isalpha((unsigned char)*p)) {
            p++;
            continue;
        }
        char w[16];
        size_t k = 0;
        while (isalpha((unsigned char)*p)) {
            if (k + 1 < sizeof(w))
                w[k++] = (char)tolower((unsigned char)*p);
            p++;
        }
        w[k] = 0;
        if (k < 2)
            continue;
        int skip = 0;
        for (size_t i = 0; i < sizeof(generic) / sizeof(generic[0]); i++)
            if (strcmp(w, generic[i]) == 0)
                skip = 1;
        for (int i = 0; i < n; i++)
            if (strcmp(out[i], w) == 0)
                skip = 1;
        if (!skip)
            str_copy(out[n++], 16, w);
    }
    return n;
}

static int flavor_in(const char *w, char (*set)[16], int n)
{
    for (int i = 0; i < n; i++)
        if (strcmp(set[i], w) == 0)
            return 1;
    return 0;
}

static int owner_score(const pl_source *s, const console_info *c)
{
    int score = 0;
    char repo[64];
    name_token(s->repo, repo, sizeof(repo));
    if (c->product[0] && repo[0])
        score += strcmp(c->product, repo) == 0 ? 4 : -4;
    char cf[FLAVOR_MAX][16], sf[FLAVOR_MAX][16];
    int cn = flavors_of(c->version, cf);
    int tagged = strcmp(s->type, "github") == 0 && s->latest[0];
    int sn = flavors_of(tagged ? s->latest : s->name, sf);
    for (int i = 0; i < cn; i++)
        score += flavor_in(cf[i], sf, sn) ? 2 : -1;
    for (int i = 0; tagged && i < sn; i++)
        if (!flavor_in(sf[i], cf, cn))
            score -= 1;
    return score;
}

static console_info *console_owners(void)
{
    if (g_nsrc <= 0)
        return NULL;
    console_info *ci = calloc((size_t)g_nsrc, sizeof(*ci));
    if (!ci)
        return NULL;
    for (int i = 0; i < g_nsrc; i++) {
        const pl_source *s = &g_src[i];
        if (console_copy_of(s, ci[i].path, sizeof(ci[i].path), ci[i].version, sizeof(ci[i].version), ci[i].product,
                            sizeof(ci[i].product)) == 0) {
            ci[i].found = 1;
            ci[i].score = owner_score(s, &ci[i]);
        }
    }
    for (int i = 0; i < g_nsrc; i++)
        for (int j = 0; ci[i].found == 1 && j < g_nsrc; j++)
            if (j != i && ci[j].found && strcmp(ci[i].path, ci[j].path) == 0 && ci[j].score > ci[i].score)
                ci[i].found = 2;
    return ci;
}

static int group_pick(const console_info *ci, int i)
{
    const pl_source *s = &g_src[i];
    int best = -1, rank = -1;
    for (int k = 0; k < g_nsrc; k++) {
        const pl_source *o = &g_src[k];
        if (strcmp(o->group, s->group) != 0)
            continue;
        int r = o->active ? 4 : o->current.file[0] ? 3 : ci && ci[k].found == 1 ? 2 : 1;
        if (r > rank || (r == rank && r == 3 && o->current.installed > g_src[best].current.installed)) {
            best = k;
            rank = r;
        }
    }
    return best;
}

static void mark_shown(console_info *ci)
{
    for (int i = 0; i < g_nsrc; i++) {
        ci[i].shown = !g_src[i].group[0] || group_pick(ci, i) == i;
        ci[i].loader = ci[i].found == 1 ? i : -1;
        for (int k = 0; ci[i].loader < 0 && g_src[i].group[0] && k < g_nsrc; k++)
            if (ci[k].found == 1 && strcmp(g_src[k].group, g_src[i].group) == 0)
                ci[i].loader = k;
    }
}

static void shown_mask_locked(int *mask)
{
    console_info *ci = console_owners();
    for (int i = 0; i < g_nsrc; i++)
        mask[i] = !g_src[i].group[0] || group_pick(ci, i) == i;
    free(ci);
}

static void state_json(sbuf *b, const pl_source *s, const plat_proc *procs, int nproc, const console_info *con,
                       const console_info *all)
{
    sb_printf(b, ",\"stoppable\":%s", stoppable(s) ? "true" : "false");
    if (con && con->found == 2) {
        sb_printf(b, ",\"pids\":[],\"running\":null,\"loaded\":false");
    } else if (is_role(s, "kernel")) {
        char fam[32];
        family_of(s, fam, sizeof(fam));
        int n = 0;
        sb_puts(b, ",\"pids\":[");
        for (int i = 0; nproc > 0 && i < nproc; i++)
            if (elf_name_matches(s, procs[i].name))
                sb_printf(b, "%s%d", n++ ? "," : "", procs[i].pid);
        sb_printf(b, "],\"running\":%s,\"loaded\":%s", n ? "true" : "null",
                  fam[0] && kload_seen(fam) ? "true" : "false");
    } else if (s->nprocs == 0 || nproc < 0) {
        sb_puts(b, ",\"running\":null,\"pids\":[],\"loaded\":false");
    } else {
        int n = 0;
        sb_puts(b, ",\"pids\":[");
        for (int i = 0; i < nproc; i++)
            if (proc_matches(s, procs[i].name))
                sb_printf(b, "%s%d", n++ ? "," : "", procs[i].pid);
        sb_printf(b, "],\"running\":%s,\"loaded\":false", n ? "true" : "false");
    }
    if (con && con->found == 1) {
        sb_puts(b, ",\"on_console\":{\"path\":");
        sb_json_str(b, con->path);
        sb_puts(b, ",\"version\":");
        sb_json_str(b, con->version);
        sb_putc(b, '}');
    } else {
        sb_puts(b, ",\"on_console\":null");
    }
    const console_info *ld = con && all && con->loader >= 0 ? &all[con->loader] : NULL;
    char lsha[65];
    if (ld && console_sha(ld->path, lsha) == 0) {
        sb_puts(b, ",\"loader\":{\"path\":");
        sb_json_str(b, ld->path);
        sb_puts(b, ",\"version\":");
        sb_json_str(b, ld->version);
        sb_puts(b, ",\"sha256\":");
        sb_json_str(b, lsha);
        sb_putc(b, '}');
    } else {
        sb_puts(b, ",\"loader\":null");
    }
    sb_puts(b, ",\"notes\":");
    sb_json_str(b, s->latest[0] ? notes_for_locked(s->id) : "");
}

static int version_newer(const char *a, const char *b);

static void source_json(sbuf *b, const pl_source *s, int with_state, const plat_proc *procs, int nproc, const console_info *con,
                        const console_info *all)
{
    sb_puts(b, "{\"id\":");
    sb_json_str(b, s->id);
    sb_puts(b, ",\"name\":");
    sb_json_str(b, s->name);
    sb_puts(b, ",\"group\":");
    sb_json_str(b, s->group);
    sb_printf(b, ",\"picked\":%s", s->active ? "true" : "false");
    if (con)
        sb_printf(b, ",\"active\":%s", con->shown ? "true" : "false");
    sb_puts(b, ",\"type\":");
    sb_json_str(b, s->type);
    sb_puts(b, ",\"kind\":");
    sb_json_str(b, s->kind);
    sb_puts(b, ",\"repo\":");
    sb_json_str(b, s->repo);
    sb_puts(b, ",\"branch\":");
    sb_json_str(b, s->branch);
    sb_puts(b, ",\"artifact\":");
    sb_json_str(b, s->artifact);
    sb_puts(b, ",\"asset\":");
    sb_json_str(b, s->asset);
    sb_puts(b, ",\"member\":");
    sb_json_str(b, s->member);
    sb_puts(b, ",\"dest\":");
    sb_json_str(b, s->dest);
    sb_puts(b, ",\"url\":");
    sb_json_str(b, s->url);
    sb_printf(b, ",\"prerelease\":%s,\"experimental\":%s,\"auto_update\":%s,\"kernel\":%s", s->prerelease ? "true" : "false",
              s->experimental ? "true" : "false", s->auto_update ? "true" : "false", s->kernel ? "true" : "false");
    runtime_json(b, s);
    if (with_state) {
        sb_puts(b, ",\"current\":");
        pl_version running = s->current;
        if (strcmp(s->id, SELF_ID) == 0 && running.file[0] && version_newer(PS5T_VERSION, running.version))
            snprintf(running.version, sizeof(running.version), "%s%s", running.version[0] == 'v' ? "v" : "", PS5T_VERSION);
        version_to_json(b, &running);
        sb_puts(b, ",\"previous\":");
        version_to_json(b, &s->previous);
        sb_puts(b, ",\"latest\":");
        sb_json_str(b, s->latest);
        sb_puts(b, ",\"latest_digest\":");
        sb_json_str(b, s->latest_digest);
        sb_puts(b, ",\"latest_name\":");
        sb_json_str(b, s->latest_name);
        sb_puts(b, ",\"latest_date\":");
        sb_json_str(b, s->latest_date);
        sb_printf(b, ",\"latest_experimental\":%s", s->latest_actions ? "true" : "false");
        sb_printf(b, ",\"pinned\":%s", s->pinned ? "true" : "false");
        sb_printf(b, ",\"needs_github\":%s,\"loadable\":%s", strcmp(s->type, "actions") == 0 && !github_linked() ? "true" : "false",
                  strcmp(s->kind, "files") != 0 ? "true" : "false");
        sb_printf(b, ",\"latest_size\":%lld,\"checked\":%lld,\"check_error\":", (long long)s->latest_size,
                  (long long)s->checked);
        sb_json_str(b, s->check_error);
        state_json(b, s, procs, nproc, con, all);
    }
    sb_putc(b, '}');
}

static int save_sources_locked(void)
{
    sbuf b;
    sb_init(&b);
    sb_putc(&b, '[');
    for (int i = 0; i < g_nsrc; i++) {
        if (i)
            sb_putc(&b, ',');
        source_json(&b, &g_src[i], 0, NULL, -1, NULL, NULL);
    }
    sb_putc(&b, ']');
    char path[PS5T_PATH_MAX];
    config_path(path, sizeof(path), "payloads.json");
    int rc = b.oom ? -1 : fs_write_atomic(path, b.p, b.len, 0644);
    sb_free(&b);
    changes_bump(CH_PAYLOADS);
    return rc;
}

static int parse_sources(const jval *arr, pl_source *out, int *n, int strict, char *err, size_t cap)
{
    *n = 0;
    if (!arr || arr->t != J_ARR) {
        str_copy(err, cap, "error.bad_request");
        return -1;
    }
    for (jval *it = arr->child; it && *n < MAX_SOURCES; it = it->next) {
        pl_source *s = &out[*n];
        memset(s, 0, sizeof(*s));
        const char *id = json_str(it, "id", "");
        const char *type = json_str(it, "type", "github");
        if (!valid_id(id)) {
            str_copy(err, cap, "error.invalid_payload_id");
            return -1;
        }
        for (int k = 0; k < *n; k++)
            if (strcmp(out[k].id, id) == 0) {
                str_copy(err, cap, "error.duplicate_payload_id");
                return -1;
            }
        str_copy(s->id, sizeof(s->id), id);
        str_copy_utf8(s->name, sizeof(s->name), json_str(it, "name", id));
        const char *grp = json_str(it, "group", "");
        if (grp[0] && !valid_id(grp)) {
            str_copy(err, cap, "error.invalid_source");
            return -1;
        }
        str_copy(s->group, sizeof(s->group), grp);
        s->active = grp[0] && json_bool(it, "picked", 0);
        const char *kind = json_str(it, "kind", "payload");
        str_copy(s->type, sizeof(s->type),
                 strcmp(type, "url") == 0 ? "url" : strcmp(type, "actions") == 0 ? "actions" : "github");
        str_copy(s->kind, sizeof(s->kind), strcmp(kind, "files") == 0 ? "files" : "payload");
        str_copy(s->repo, sizeof(s->repo), json_str(it, "repo", ""));
        str_copy(s->branch, sizeof(s->branch), json_str(it, "branch", ""));
        str_copy(s->artifact, sizeof(s->artifact), json_str(it, "artifact", "Payload"));
        str_copy(s->asset, sizeof(s->asset), json_str(it, "asset", "*.elf"));
        str_copy(s->member, sizeof(s->member), json_str(it, "member", ""));
        str_copy(s->dest, sizeof(s->dest), json_str(it, "dest", ""));
        str_copy(s->url, sizeof(s->url), json_str(it, "url", ""));
        s->prerelease = json_bool(it, "prerelease", 0);
        s->experimental = strcmp(s->type, "github") == 0 && json_bool(it, "experimental", 0);
        s->auto_update = json_bool(it, "auto_update", 0);
        s->kernel = json_bool(it, "kernel", 0) || looks_kernel(s);
        const jval *rv = json_get(it, "role");
        s->has_role = rv != NULL;
        const char *role = rv && rv->t == J_STR ? rv->s : "";
        int bad_meta = rv && (rv->t != J_STR || (role[0] && !role_norm(role)));
        if (!bad_meta && role[0])
            str_copy(s->role, sizeof(s->role), role);
        if (is_role(s, "files") != (strcmp(s->kind, "files") == 0) && role[0])
            bad_meta = 1;
        const jval *pv = json_get(it, "procs");
        if (pv && pv->t != J_NULL) {
            if (pv->t != J_ARR || json_len(pv) > MAX_PROCS)
                bad_meta = 1;
            for (jval *x = pv->t == J_ARR ? pv->child : NULL; x && !bad_meta; x = x->next) {
                if (x->t != J_STR || !valid_proc(x->s))
                    bad_meta = 1;
                else
                    str_copy(s->procs[s->nprocs++], PROC_NAME_MAX, x->s);
            }
        }
        const jval *ov = json_get(it, "ports");
        if (ov && ov->t != J_NULL) {
            if (ov->t != J_ARR || json_len(ov) > MAX_PORTS)
                bad_meta = 1;
            for (jval *x = ov->t == J_ARR ? ov->child : NULL; x && !bad_meta; x = x->next) {
                if (x->t != J_NUM || x->n < 1 || x->n > 65535 || x->n != (double)(int)x->n)
                    bad_meta = 1;
                else
                    s->ports[s->nports++] = (int)x->n;
            }
        }
        const jval *wv = json_get(it, "web_port");
        s->has_web = wv != NULL;
        if (wv && wv->t != J_NULL) {
            if (wv->t != J_NUM || wv->n < 0 || wv->n > 65535 || wv->n != (double)(int)wv->n)
                bad_meta = 1;
            else
                s->web_port = (int)wv->n;
        }
        const char *wp = json_str(it, "web_path", "/");
        if (!valid_web_path(wp))
            bad_meta = 1;
        else
            str_copy(s->web_path, sizeof(s->web_path), wp[0] ? wp : "/");
        const char *cfg = json_str(it, "config", "");
        if (cfg[0]) {
            char cnorm[PS5T_PATH_MAX];
            if (config_policy(cfg, cnorm, sizeof(cnorm)) == 0 && strlen(cnorm) < sizeof(s->config)) {
                str_copy(s->config, sizeof(s->config), cnorm);
            } else if (strict) {
                str_copy(err, cap, "error.config_not_allowed");
                return -1;
            }
        }
        if (bad_meta) {
            str_copy(err, cap, "error.invalid_source");
            return -1;
        }
        settle_role(s);
        int bad = strcmp(s->type, "url") == 0 ? strncmp(s->url, "https://", 8) != 0
                                               : (!strchr(s->repo, '/') || strchr(s->repo, ' ') || strstr(s->repo, ".."));
        if (strchr(s->branch, ' ') || strstr(s->branch, "..") || strchr(s->artifact, '/'))
            bad = 1;
        if (strcmp(s->kind, "files") == 0 && (s->dest[0] != '/' || strstr(s->dest, "..") || strcmp(s->dest, "/") == 0))
            bad = 1;
        if (bad) {
            str_copy(err, cap, "error.invalid_source");
            return -1;
        }
        if (strcmp(s->kind, "files") == 0) {
            char norm[PS5T_PATH_MAX];
            if (dest_policy(s->dest, norm, sizeof(norm)) == 0 && strlen(norm) < sizeof(s->dest)) {
                str_copy(s->dest, sizeof(s->dest), norm);
            } else if (strict) {
                str_copy(err, cap, "error.dest_not_allowed");
                return -1;
            }
        }
        (*n)++;
    }
    return 0;
}

int payloads_set_sources(const jval *arr, char *err, size_t cap)
{
    pl_source *tmp = calloc(MAX_SOURCES, sizeof(pl_source));
    if (!tmp) {
        str_copy(err, cap, "error.out_of_memory");
        return -1;
    }
    int n = 0;
    if (parse_sources(arr, tmp, &n, 1, err, cap) != 0) {
        free(tmp);
        return -1;
    }
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < n; i++) {
        load_meta_locked(&tmp[i]);
        for (int k = 0; k < g_nsrc; k++) {
            if (!tmp[i].has_web && strcmp(g_src[k].id, tmp[i].id) == 0)
                copy_web(&tmp[i], &g_src[k]);
            if (strcmp(g_src[k].id, tmp[i].id) == 0 && strcmp(g_src[k].repo, tmp[i].repo) == 0 &&
                strcmp(g_src[k].url, tmp[i].url) == 0) {
                str_copy(tmp[i].latest, sizeof(tmp[i].latest), g_src[k].latest);
                str_copy(tmp[i].latest_url, sizeof(tmp[i].latest_url), g_src[k].latest_url);
                str_copy(tmp[i].latest_digest, sizeof(tmp[i].latest_digest), g_src[k].latest_digest);
                str_copy(tmp[i].latest_name, sizeof(tmp[i].latest_name), g_src[k].latest_name);
                str_copy(tmp[i].latest_date, sizeof(tmp[i].latest_date), g_src[k].latest_date);
                tmp[i].latest_actions = tmp[i].experimental == g_src[k].experimental ? g_src[k].latest_actions : 0;
                tmp[i].latest_size = g_src[k].latest_size;
                tmp[i].checked = g_src[k].checked;
            }
        }
    }
    memcpy(g_src, tmp, sizeof(pl_source) * (size_t)n);
    g_nsrc = n;
    int rc = save_sources_locked();
    pthread_mutex_unlock(&g_lock);
    free(tmp);
    if (rc != 0)
        str_copy(err, cap, "error.save_failed");
    return rc;
}

int payloads_patch_source(const jval *o, char *err, size_t cap)
{
    const char *id = json_str(o, "id", "");
    const jval *au = json_get(o, "auto_update"), *ex = json_get(o, "experimental"), *pk = json_get(o, "picked");
    if ((au && au->t != J_BOOL) || (ex && ex->t != J_BOOL) || (pk && pk->t != J_BOOL) || (!au && !ex && !pk)) {
        str_copy(err, cap, "error.bad_request");
        return -1;
    }
    pthread_mutex_lock(&g_lock);
    pl_source *s = NULL;
    for (int i = 0; i < g_nsrc; i++)
        if (strcmp(g_src[i].id, id) == 0)
            s = &g_src[i];
    int rc = -1;
    if (!s) {
        str_copy(err, cap, "error.not_found");
    } else if (ex && ex->b && strcmp(s->type, "github") != 0) {
        str_copy(err, cap, "error.invalid_source");
    } else if (pk && !s->group[0]) {
        str_copy(err, cap, "error.invalid_source");
    } else {
        if (au)
            s->auto_update = au->b;
        if (ex && s->experimental != ex->b) {
            s->experimental = ex->b;
            s->latest_actions = 0;
        }
        if (pk && pk->b) {
            char grp[sizeof(s->group)];
            str_copy(grp, sizeof(grp), s->group);
            for (int i = 0; i < g_nsrc; i++)
                if (strcmp(g_src[i].group, grp) == 0)
                    g_src[i].active = &g_src[i] == s;
        } else if (pk) {
            s->active = 0;
        }
        rc = save_sources_locked();
        if (rc != 0)
            str_copy(err, cap, "error.save_failed");
    }
    pthread_mutex_unlock(&g_lock);
    return rc;
}

static int64_t g_next_probe;
static int64_t g_probe_quiet;

static void elfldr_seen_locked(int up)
{
    if (g_elfldr_up != up)
        changes_bump(CH_PAYLOADS);
    g_elfldr_up = up;
}

#define SEND_QUIET_SECS 90

static void sweep_dir(const char *id, const pl_version *cur, const pl_version *prev);

static int autoload_sync(const char *id);
static int reload_live(const pl_source *s, job *j);
static int restart_pending_saved(void);
static int autoload_override(char *out, size_t cap);
typedef struct {
    char entry[24];
    char dir[PS5T_PATH_MAX];
} al_list;

#define AUTOLOAD_LISTS 24

static int autoload_lists(al_list *out, int max);
static const char *ext_of(const char *name);

static int autoload_held(const char *id);

static int autoload_listed(const char *id)
{
    ps5t_config c;
    config_get(&c);
    for (int i = 0; i < c.autoload_count; i++)
        if (strcmp(c.autoload[i].id, id) == 0)
            return 1;
    return 0;
}

static void self_autoload_refresh(void)
{
    char src[PS5T_PATH_MAX], dst[PS5T_PATH_MAX], fname[64];
    if (payloads_file(SELF_ID, src, sizeof(src)) != 0)
        return;
    snprintf(fname, sizeof(fname), "%s%s", SELF_ID, ext_of(src));
    al_list lists[AUTOLOAD_LISTS];
    int nl = autoload_lists(lists, AUTOLOAD_LISTS);
    for (int i = 0; i <= nl; i++) {
        if (i == nl && strcmp(lists[0].dir, AUTOLOAD_DIR) == 0)
            break;
        ps5t_path(dst, sizeof(dst), "%s/%s", i < nl ? lists[i].dir : AUTOLOAD_DIR, fname);
        if (strcmp(src, dst) != 0 && fs_is_file(dst) && fs_copy(src, dst, 0644) != 0)
            log_msg("autoload: could not refresh %s", dst);
    }
    const char *app = plat_self_elf();
    if (strcmp(src, app) != 0 && fs_is_file(app) && fs_copy(src, app, 0644) != 0)
        log_msg("self: could not refresh %s", app);
    pldmgr_refresh(src, fname);
}

static int autoload_after_change(const pl_source *s)
{
    if (strcmp(s->id, SELF_ID) == 0)
        self_autoload_refresh();
    return autoload_sync(s->id) && !autoload_held(s->id);
}

static int probe_elfldr(void)
{
    ps5t_config c;
    config_get(&c);
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    char port[8];
    snprintf(port, sizeof(port), "%d", c.elfldr_port);
    if (getaddrinfo(c.elfldr_host, port, &hints, &res) != 0 || !res)
        return 0;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    int up = 0;
    if (fd >= 0) {
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
        int r = connect(fd, res->ai_addr, res->ai_addrlen);
        if (r == 0) {
            up = 1;
        } else if (errno == EINPROGRESS) {
            struct pollfd pfd = {fd, POLLOUT, 0};
            if (poll(&pfd, 1, 500) == 1) {
                int e = 0;
                socklen_t el = sizeof(e);
                getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &el);
                up = e == 0;
            }
        }
        close(fd);
    }
    freeaddrinfo(res);
    return up;
}

static void *monitor(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&g_lock);
    while (g_mon_running) {
        pthread_mutex_unlock(&g_lock);
        ps5t_config c;
        config_get(&c);
        int64_t now = now_mono();
        pthread_mutex_lock(&g_lock);
        int probe = now >= g_next_probe && now >= g_probe_quiet;
        pthread_mutex_unlock(&g_lock);
        int up = probe ? probe_elfldr() : 0;
        int due = 0;
        pthread_mutex_lock(&g_lock);
        if (probe) {
            elfldr_seen_locked(up);
            g_next_probe = now + (changes_watched() ? 10 : 60);
        }
        int64_t wall = plat_wall_clock(), every = (int64_t)c.update_interval_h * 3600;
        if (!g_next_auto) {
            g_next_auto = now + 300;
            g_last_auto_wall = wall;
        }
        if (c.auto_update && wall - g_last_auto_wall >= every && g_next_auto > now + 60)
            g_next_auto = now + 60;
        if (c.auto_update && now >= g_next_auto) {
            g_next_auto = now + every;
            g_last_auto_wall = wall;
            due = 1;
        }
        if (due) {
            pthread_mutex_unlock(&g_lock);
            payloads_auto_submit();
            pthread_mutex_lock(&g_lock);
        }
        if (g_self_auto_updated && g_restart_hook) {
            int (*hook)(void) = g_restart_hook;
            pthread_mutex_unlock(&g_lock);
            int busy = jobs_active(NULL);
            int rc = busy ? 1 : hook();
            pthread_mutex_lock(&g_lock);
            if (rc <= 0)
                g_self_auto_updated = 0;
            if (rc < 0)
                log_msg("payloads: restart after self update failed");
        }
        if (g_mon_running)
            cond_wait_ms(&g_cond, &g_lock, 10000);
    }
    pthread_mutex_unlock(&g_lock);
    return NULL;
}

void payloads_set_restart_hook(int (*fn)(void))
{
    pthread_mutex_lock(&g_lock);
    g_restart_hook = fn;
    pthread_mutex_unlock(&g_lock);
}

static int self_auto_once_locked(void)
{
    char marker[PS5T_PATH_MAX];
    config_path(marker, sizeof(marker), "auto-update-default");
    if (fs_is_file(marker))
        return 0;
    int changed = 0;
    for (int i = 0; i < g_nsrc; i++)
        if (strcmp(g_src[i].id, SELF_ID) == 0 && !g_src[i].auto_update) {
            g_src[i].auto_update = 1;
            changed = 1;
        }
    if (fs_write_atomic(marker, "1\n", 2, 0644) != 0)
        log_msg("payloads: auto-update default marker not saved");
    return changed | 2;
}

int payloads_init(void)
{
    pl_source *tmp = calloc(MAX_SOURCES, sizeof(pl_source));
    char path[PS5T_PATH_MAX];
    config_path(path, sizeof(path), "payloads.json");
    char *text = NULL;
    size_t len = 0;
    int n = 0;
    if (tmp && fs_read_all(path, &text, &len, 1 << 20) == 0) {
        jval *arr = json_parse(text, len);
        char err[64];
        if (parse_sources(arr, tmp, &n, 0, err, sizeof(err)) != 0)
            n = 0;
        json_free(arr);
        free(text);
    }
    pthread_mutex_lock(&g_lock);
    if (n > 0) {
        memcpy(g_src, tmp, sizeof(pl_source) * (size_t)n);
        g_nsrc = n;
    } else {
        defaults_locked();
    }
    for (int i = 0; i < g_nsrc; i++)
        load_meta_locked(&g_src[i]);
    g_restart_console = restart_pending_saved();
    int merged = merge_defaults_locked(n > 0);
    int first = self_auto_once_locked();
    if ((merged || (first & 1)) && save_sources_locked() != 0)
        log_msg("payloads: merged sources not saved");
    for (int i = 0; i < g_nsrc; i++) {
        load_meta_locked(&g_src[i]);
        sweep_dir(g_src[i].id, &g_src[i].current, &g_src[i].previous);
    }
    g_mon_running = 1;
    cond_init_mono(&g_cond);
    int rc = thread_spawn(&g_mon, PS5T_STACK_SMALL, monitor, NULL);
    if (rc != 0)
        g_mon_running = 0;
    pthread_mutex_unlock(&g_lock);
    free(tmp);
    if (first & 2) {
        jval *on = json_parse("{\"auto_update\":true}", 20);
        char err[64];
        if (!on || config_apply_json(on, err, sizeof(err)) != 0)
            log_msg("payloads: automatic updates not switched on");
        json_free(on);
    }
    return rc;
}

void payloads_stop(void)
{
    pthread_mutex_lock(&g_lock);
    int was = g_mon_running;
    g_mon_running = 0;
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);
    if (was)
        pthread_join(g_mon, NULL);
}

int payloads_elfldr_up(void)
{
    pthread_mutex_lock(&g_lock);
    int up = g_elfldr_up;
    pthread_mutex_unlock(&g_lock);
    return up;
}

static int proc_snapshot(plat_proc **out)
{
    *out = calloc(PROC_SCAN_MAX, sizeof(plat_proc));
    if (!*out)
        return -1;
    int n = plat_proc_list(*out, PROC_SCAN_MAX);
    if (n < 0) {
        free(*out);
        *out = NULL;
    }
    return n;
}

int payloads_ports(int *out, int max)
{
    int n = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_nsrc; i++)
        for (int k = 0; k < g_src[i].nports && n < max; k++)
            if (g_src[i].ports[k] != g_src[i].web_port)
                out[n++] = g_src[i].ports[k];
    pthread_mutex_unlock(&g_lock);
    return n;
}

int payloads_web(pl_web *out, int max)
{
    int n = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_nsrc && n < max; i++) {
        const pl_source *s = &g_src[i];
        if (s->web_port <= 0 || strcmp(s->id, SELF_ID) == 0)
            continue;
        int dup = 0;
        for (int k = 0; k < n; k++)
            if (out[k].port == s->web_port)
                dup = 1;
        if (dup)
            continue;
        str_copy(out[n].id, sizeof(out[n].id), s->id);
        str_copy(out[n].name, sizeof(out[n].name), s->name);
        out[n].port = s->web_port;
        str_copy(out[n].path, sizeof(out[n].path), s->web_path[0] ? s->web_path : "/");
        n++;
    }
    pthread_mutex_unlock(&g_lock);
    return n;
}

void payloads_json(sbuf *b)
{
    plat_proc *procs = NULL;
    int nproc = proc_snapshot(&procs);
    pthread_mutex_lock(&g_lock);
    console_info *con = console_owners();
    if (con)
        mark_shown(con);
    sb_printf(b, "{\"elfldr\":%s,\"restart\":{\"console\":%s,\"self\":%s},\"sources\":[", g_elfldr_up ? "true" : "false",
              g_restart_console ? "true" : "false", g_restart_self ? "true" : "false");
    for (int i = 0; i < g_nsrc; i++) {
        if (i)
            sb_putc(b, ',');
        source_json(b, &g_src[i], 1, procs, nproc, con ? &con[i] : NULL, con);
    }
    char (*ids)[32] = calloc(MAX_SOURCES, sizeof(*ids));
    int nids = 0;
    for (int i = 0; ids && i < g_nsrc; i++)
        if (g_src[i].kernel && g_src[i].current.file[0])
            str_copy(ids[nids++], sizeof(ids[0]), g_src[i].id);
    pthread_mutex_unlock(&g_lock);
    free(con);
    free(procs);
    sb_puts(b, "],\"autoload_held\":[");
    for (int i = 0, n = 0; i < nids; i++)
        if (autoload_held(ids[i])) {
            if (n++)
                sb_putc(b, ',');
            sb_json_str(b, ids[i]);
        }
    sb_puts(b, "]}");
    free(ids);
}

void payloads_processes_json(sbuf *b)
{
    plat_proc *procs = NULL;
    int nproc = proc_snapshot(&procs);
    int self = (int)getpid();
    pthread_mutex_lock(&g_lock);
    sb_printf(b, "{\"ok\":%s,\"processes\":[", nproc >= 0 ? "true" : "false");
    int n = 0;
    for (int i = 0; i < nproc; i++) {
        const pl_source *src = NULL;
        for (int k = 0; k < g_nsrc && !src; k++)
            if (proc_matches(&g_src[k], procs[i].name))
                src = &g_src[k];
        if (!src && !str_ends_with(procs[i].name, ".elf"))
            continue;
        sb_printf(b, "%s{\"pid\":%d,\"name\":", n++ ? "," : "", procs[i].pid);
        sb_json_str(b, procs[i].name);
        sb_puts(b, ",\"source\":");
        if (src)
            sb_json_str(b, src->id);
        else
            sb_puts(b, "null");
        sb_printf(b, ",\"self\":%s}", procs[i].pid == self ? "true" : "false");
    }
    sb_puts(b, "]}");
    pthread_mutex_unlock(&g_lock);
    free(procs);
}

static int get_source(const char *id, pl_source *out)
{
    int rc = -1;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_nsrc; i++)
        if (strcmp(g_src[i].id, id) == 0) {
            *out = g_src[i];
            rc = 0;
        }
    pthread_mutex_unlock(&g_lock);
    return rc;
}

static int same_origin(const pl_source *a, const pl_source *b)
{
    return strcmp(a->id, b->id) == 0 && strcmp(a->type, b->type) == 0 && strcmp(a->repo, b->repo) == 0 &&
           strcmp(a->url, b->url) == 0 && strcmp(a->branch, b->branch) == 0 && strcmp(a->artifact, b->artifact) == 0 &&
           strcmp(a->asset, b->asset) == 0 && a->prerelease == b->prerelease && a->experimental == b->experimental;
}

static void put_latest(const pl_source *s)
{
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_nsrc; i++) {
        pl_source *d = &g_src[i];
        if (!same_origin(d, s))
            continue;
        str_copy(d->latest, sizeof(d->latest), s->latest);
        str_copy(d->latest_url, sizeof(d->latest_url), s->latest_url);
        str_copy(d->latest_digest, sizeof(d->latest_digest), s->latest_digest);
        str_copy(d->latest_name, sizeof(d->latest_name), s->latest_name);
        str_copy(d->latest_date, sizeof(d->latest_date), s->latest_date);
        d->latest_actions = s->latest_actions;
        d->latest_size = s->latest_size;
        d->checked = s->checked;
        str_copy(d->check_error, sizeof(d->check_error), s->check_error);
    }
    pthread_mutex_unlock(&g_lock);
}

static void set_check_error(pl_source *s, const char *e)
{
    str_copy(s->check_error, sizeof(s->check_error), e);
    s->checked = now_unix();
}

static jval *gh_get_as(const char *url, job *j, int *status, char *err, size_t cap, int with_auth);

static jval *gh_get(const char *url, job *j, int *status, char *err, size_t cap)
{
    jval *o = gh_get_as(url, j, status, err, cap, 1);
    if (o || *status != 401 || !github_linked())
        return o;
    if (github_renew(1) == 0) {
        o = gh_get_as(url, j, status, err, cap, 1);
        if (o)
            err[0] = 0;
        if (o || *status != 401)
            return o;
    }
    o = gh_get_as(url, j, status, err, cap, 0);
    if (o)
        err[0] = 0;
    return o;
}

static jval *gh_get_as(const char *url, job *j, int *status, char *err, size_t cap, int with_auth)
{
    gh_headers h;
    github_headers(&h, NULL, with_auth);
    https_req rq;
    memset(&rq, 0, sizeof(rq));
    rq.method = "GET";
    rq.url = url;
    rq.headers = h.list;
    rq.max_body = 8 << 20;
    rq.follow = 1;
    rq.cancel = job_cancel_flag(j);
    https_resp rs;
    https_resp_init(&rs);
    int rc = https_do(&rq, &rs);
    *status = rc == 0 ? rs.status : 0;
    jval *o = rc == 0 && rs.status == 200 ? json_parse(rs.body.p, rs.body.len) : NULL;
    if (rc == 0 && rs.status == 401 && with_auth)
        github_note_rejected(rs.body.p, rs.body.len);
    https_resp_free(&rs);
    if (!o) {
        if (rc != 0)
            str_copy(err, cap, "error.network");
        else if (*status == 404)
            str_copy(err, cap, "error.release_not_found");
        else if (*status == 403 || *status == 429)
            str_copy(err, cap, "error.rate_limited");
        else if (*status == 401)
            str_copy(err, cap, "error.invalid_token");
        else
            str_copy(err, cap, "error.github");
    }
    return o;
}

static int is_sidecar(const char *name)
{
    static const char *const ext[] = {".sha256", ".sha512", ".sha1", ".md5", ".sig", ".asc", ".minisig", ".sum", ".sha256sum"};
    static const char *const whole[] = {"SHA256SUMS", "SHA512SUMS", "SHA1SUMS", "MD5SUMS", "checksums.txt"};
    size_t n = strlen(name);
    for (size_t i = 0; i < sizeof(ext) / sizeof(ext[0]); i++) {
        size_t e = strlen(ext[i]);
        if (n > e && strcasecmp(name + n - e, ext[i]) == 0)
            return 1;
    }
    for (size_t i = 0; i < sizeof(whole) / sizeof(whole[0]); i++)
        if (strcasecmp(name, whole[i]) == 0)
            return 1;
    return 0;
}

static int has_ext(const char *name, const char *ext)
{
    size_t n = strlen(name), k = strlen(ext);
    return n > k && strcasecmp(name + n - k, ext) == 0;
}

static const jval *only_zip(const pl_source *s, const jval *assets)
{
    const jval *zip = NULL;
    if (!has_ext(s->asset, ".elf"))
        return NULL;
    for (const jval *a = assets ? assets->child : NULL; a; a = a->next) {
        if (!has_ext(json_str(a, "name", ""), ".zip"))
            continue;
        if (zip)
            return NULL;
        zip = a;
    }
    return zip;
}

static int from_release_zip(const pl_source *s)
{
    return strcmp(s->type, "github") == 0 && !s->latest_actions && has_ext(s->asset, ".elf") && has_ext(s->latest_name, ".zip");
}

static int pick_asset(pl_source *s, const jval *rel)
{
    const jval *assets = json_get(rel, "assets");
    const char *pat = s->asset[0] ? s->asset : "*";
    const jval *a = assets ? assets->child : NULL;
    while (a && (!glob_match(pat, json_str(a, "name", "")) || (is_sidecar(json_str(a, "name", "")) && !is_sidecar(pat))))
        a = a->next;
    if (!a)
        a = only_zip(s, assets);
    if (a) {
        const char *name = json_str(a, "name", "");
        str_copy(s->latest, sizeof(s->latest), json_str(rel, "tag_name", "?"));
        str_copy(s->latest_date, sizeof(s->latest_date), json_str(rel, "published_at", ""));
        s->latest_actions = 0;
        str_copy(s->latest_url, sizeof(s->latest_url), json_str(a, "browser_download_url", ""));
        str_copy(s->latest_name, sizeof(s->latest_name), name);
        const char *dg = json_str(a, "digest", "");
        str_copy(s->latest_digest, sizeof(s->latest_digest), strncmp(dg, "sha256:", 7) == 0 ? dg + 7 : "");
        s->latest_size = (int64_t)json_int(a, "size", 0, 0, INT64_MAX);
        return 0;
    }
    return -1;
}

static void notes_store(const char *id, const char *body)
{
    size_t n = strlen(body);
    if (n > NOTES_MAX) {
        n = NOTES_MAX;
        while (n > 0 && ((unsigned char)body[n] & 0xC0) == 0x80)
            n--;
    }
    pthread_mutex_lock(&g_lock);
    int slot = -1;
    for (int i = 0; i < MAX_SOURCES && slot < 0; i++)
        if (strcmp(g_notes[i].id, id) == 0)
            slot = i;
    for (int i = 0; i < MAX_SOURCES && slot < 0; i++) {
        int live = 0;
        for (int k = 0; k < g_nsrc; k++)
            live |= strcmp(g_src[k].id, g_notes[i].id) == 0;
        if (!g_notes[i].id[0] || !live)
            slot = i;
    }
    if (slot >= 0) {
        str_copy(g_notes[slot].id, sizeof(g_notes[slot].id), id);
        memcpy(g_notes[slot].text, body, n);
        g_notes[slot].text[n] = 0;
    }
    pthread_mutex_unlock(&g_lock);
}

static int resolve_release(pl_source *s, const char *want, job *j, char *err, size_t cap)
{
    sbuf url;
    sb_init(&url);
    if (want && want[0]) {
        sb_printf(&url, "%s/repos/%s/releases/tags/", github_api_base(), s->repo);
        url_encode(&url, want);
    } else if (s->prerelease) {
        sb_printf(&url, "%s/repos/%s/releases?per_page=10", github_api_base(), s->repo);
    } else {
        sb_printf(&url, "%s/repos/%s/releases/latest", github_api_base(), s->repo);
    }
    int status;
    jval *o = gh_get(url.p, j, &status, err, cap);
    sb_free(&url);
    if (!o)
        return -1;
    const jval *rel = o->t == J_ARR ? o->child : o;
    while (rel && (json_bool(rel, "draft", 0) || pick_asset(s, rel) != 0))
        rel = rel->next;
    int rc = rel ? 0 : -1;
    if (rc == 0 && !(want && want[0]))
        notes_store(s->id, json_str(rel, "body", ""));
    json_free(o);
    if (rc != 0)
        str_copy(err, cap, "error.asset_not_found");
    return rc;
}

static int artifact_matches(const pl_source *s, const jval *a, const char *want)
{
    if (json_bool(a, "expired", 0))
        return 0;
    if (!glob_match(s->artifact[0] ? s->artifact : "*", json_str(a, "name", "")))
        return 0;
    const jval *run = json_get(a, "workflow_run");
    double from = json_num(run, "head_repository_id", 0);
    if (from != json_num(run, "repository_id", from))
        return 0;
    if (s->branch[0] && strcmp(json_str(run, "head_branch", ""), s->branch) != 0)
        return 0;
    if (want && want[0]) {
        char rid[32];
        snprintf(rid, sizeof(rid), "%.0f", json_num(run, "id", 0));
        if (strcmp(rid, want) != 0 && strcmp(json_str(a, "name", ""), want) != 0)
            return 0;
    }
    return 1;
}

static void artifact_version(const jval *a, char *out, size_t cap)
{
    const jval *run = json_get(a, "workflow_run");
    const char *sha = json_str(run, "head_sha", "");
    char date[11] = "";
    str_copy(date, sizeof(date), json_str(a, "created_at", ""));
    snprintf(out, cap, "%.0f%s%.7s%s%s", json_num(run, "id", 0), sha[0] ? "-" : "", sha, date[0] ? " " : "", date);
}

static int actions_pick(pl_source *s, const jval *arr, const char *want);

static int resolve_actions(pl_source *s, const char *want, job *j, char *err, size_t cap)
{
    int rc = -1;
    for (int page = 1; page <= ACTIONS_MAX_PAGES && rc != 0; page++) {
        sbuf url;
        sb_init(&url);
        sb_printf(&url, "%s/repos/%s/actions/artifacts?per_page=100&page=%d", github_api_base(), s->repo, page);
        if (s->artifact[0] && !strpbrk(s->artifact, "*?[")) {
            sb_puts(&url, "&name=");
            url_encode(&url, s->artifact);
        }
        int status;
        jval *o = gh_get(url.p, j, &status, err, cap);
        sb_free(&url);
        if (!o)
            return -1;
        const jval *arr = json_get(o, "artifacts");
        int count = 0;
        for (jval *a = arr ? arr->child : NULL; a; a = a->next)
            count++;
        rc = actions_pick(s, arr, want);
        json_free(o);
        if (count < 100)
            break;
    }
    if (rc != 0)
        str_copy(err, cap, "error.artifact_not_found");
    return rc;
}

static int actions_pick(pl_source *s, const jval *arr, const char *want)
{
    int rc = -1;
    for (jval *a = arr ? arr->child : NULL; a; a = a->next) {
        if (!artifact_matches(s, a, want))
            continue;
        artifact_version(a, s->latest, sizeof(s->latest));
        str_copy(s->latest_date, sizeof(s->latest_date), json_str(a, "created_at", ""));
        s->latest_actions = 1;
        str_copy(s->latest_url, sizeof(s->latest_url), json_str(a, "archive_download_url", ""));
        snprintf(s->latest_name, sizeof(s->latest_name), "%s.zip", json_str(a, "name", "artifact"));
        const char *dg = json_str(a, "digest", "");
        str_copy(s->latest_digest, sizeof(s->latest_digest), strncmp(dg, "sha256:", 7) == 0 ? dg + 7 : "");
        s->latest_size = (int64_t)json_int(a, "size_in_bytes", 0, 0, INT64_MAX);
        rc = 0;
        break;
    }
    return rc;
}

static int resolve_latest(pl_source *s, const char *want, job *j, char *err, size_t cap)
{
    s->check_error[0] = 0;
    int rc = 0;
    if (strcmp(s->type, "url") == 0) {
        str_copy(s->latest, sizeof(s->latest), "url");
        str_copy(s->latest_url, sizeof(s->latest_url), s->url);
        const char *slash = strrchr(s->url, '/');
        str_copy(s->latest_name, sizeof(s->latest_name), slash && slash[1] ? slash + 1 : "download");
        char *q = strchr(s->latest_name, '?');
        if (q)
            *q = 0;
        s->latest_digest[0] = 0;
        s->latest_size = 0;
    } else if (strcmp(s->type, "actions") == 0) {
        rc = resolve_actions(s, want, j, err, cap);
    } else if (want && strncmp(want, "run:", 4) == 0) {
        rc = github_linked() ? resolve_actions(s, want + 4, j, err, cap) : -1;
        if (rc != 0 && !github_linked())
            str_copy(err, cap, "error.github_signin_required");
    } else {
        rc = resolve_release(s, want, j, err, cap);
        if (s->experimental && github_linked() && !(want && want[0])) {
            pl_source *t = malloc(sizeof(*t));
            char terr[64];
            if (t) {
                *t = *s;
                if (resolve_actions(t, NULL, j, terr, sizeof(terr)) == 0 && (rc != 0 || strcmp(t->latest_date, s->latest_date) > 0)) {
                    str_copy(s->latest, sizeof(s->latest), t->latest);
                    str_copy(s->latest_url, sizeof(s->latest_url), t->latest_url);
                    str_copy(s->latest_name, sizeof(s->latest_name), t->latest_name);
                    str_copy(s->latest_digest, sizeof(s->latest_digest), t->latest_digest);
                    str_copy(s->latest_date, sizeof(s->latest_date), t->latest_date);
                    s->latest_size = t->latest_size;
                    s->latest_actions = 1;
                    rc = 0;
                }
                free(t);
            }
        }
    }
    if (strcmp(s->type, "github") != 0 && !(want && want[0]))
        notes_store(s->id, "");
    if (rc != 0)
        set_check_error(s, err);
    else
        s->checked = now_unix();
    return rc;
}

static int check_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    (void)arg;
    (void)res;
    pthread_mutex_lock(&g_lock);
    int n = 0, mask[MAX_SOURCES];
    char ids[MAX_SOURCES][32];
    shown_mask_locked(mask);
    for (int i = 0; i < g_nsrc; i++)
        if (mask[i])
            str_copy(ids[n++], sizeof(ids[0]), g_src[i].id);
    pthread_mutex_unlock(&g_lock);
    int failures = 0;
    for (int i = 0; i < n; i++) {
        if (job_cancelled(j)) {
            str_copy(err, cap, "error.cancelled");
            return -1;
        }
        pl_source s;
        if (get_source(ids[i], &s) != 0)
            continue;
        job_progress(j, i * 100 / (n ? n : 1), "job.checking", s.name);
        char e[64] = "";
        if (resolve_latest(&s, NULL, j, e, sizeof(e)) != 0)
            failures++;
        if (job_cancelled(j)) {
            str_copy(err, cap, "error.cancelled");
            return -1;
        }
        put_latest(&s);
    }
    if (failures == n && n > 0) {
        str_copy(err, cap, "error.check_failed");
        return -1;
    }
    return 0;
}

static const char *ext_of(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot && (strcasecmp(dot, ".bin") == 0) ? ".bin" : ".elf";
}

static void fetch_progress(void *ctx, int64_t done, int64_t total)
{
    job *j = ctx;
    int pct = 20 + (int)(done * 50 / total);
    job_progress(j, pct > 70 ? 70 : pct, "job.downloading", NULL);
}

static int http_fetch(const char *url, const char *const *hdrs, int follow, FILE *f, job *j, char *location,
                      size_t lcap)
{
    https_req rq;
    memset(&rq, 0, sizeof(rq));
    rq.method = "GET";
    rq.url = url;
    rq.headers = hdrs;
    rq.sink = f;
    rq.follow = follow;
    rq.max_body = (size_t)PAYLOAD_MAX_BYTES;
    rq.timeout_s = DOWNLOAD_TIMEOUT_S;
    rq.cancel = job_cancel_flag(j);
    if (j) {
        rq.progress = fetch_progress;
        rq.progress_ctx = j;
    }
    https_resp rs;
    https_resp_init(&rs);
    int rc = https_do(&rq, &rs);
    int status = rc == 0 ? rs.status : -1;
    if (location && (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) &&
        https_header(&rs, "Location", location, lcap) != 0)
        location[0] = 0;
    https_resp_free(&rs);
    return status;
}

static int download(const pl_source *s, const char *tmp, job *j, char *err, size_t cap)
{
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        str_copy(err, cap, "error.io");
        return -1;
    }
    int status;
    if (strcmp(s->type, "actions") == 0 || s->latest_actions) {
        if (!github_linked()) {
            fclose(f);
            unlink(tmp);
            str_copy(err, cap, "error.github_signin_required");
            return -1;
        }
        gh_headers h;
        github_headers(&h, NULL, 1);
        char *loc = malloc(4096);
        if (!loc) {
            fclose(f);
            unlink(tmp);
            str_copy(err, cap, "error.out_of_memory");
            return -1;
        }
        loc[0] = 0;
        status = http_fetch(s->latest_url, h.list, 0, f, j, loc, 4096);
        if (status >= 300 && status < 400 &&
            (strncmp(loc, "https://", 8) == 0 ||
             (strncmp(loc, "http://", 7) == 0 && strncmp(s->latest_url, "http://", 7) == 0))) {
            if (fseek(f, 0, SEEK_SET) != 0 || ftruncate(fileno(f), 0) != 0)
                status = -1;
            else
                status = http_fetch(loc, NULL, 1, f, j, NULL, 0);
        }
        free(loc);
        if (status == 401 || status == 403) {
            fclose(f);
            unlink(tmp);
            str_copy(err, cap, status == 401 ? "error.invalid_token" : "error.github");
            return -1;
        }
    } else {
        static const char *const hdrs[] = {"Accept: application/octet-stream", NULL};
        status = http_fetch(s->latest_url, hdrs, 1, f, j, NULL, 0);
    }
    if (fclose(f) != 0)
        status = -1;
    if (status != 200) {
        unlink(tmp);
        str_copy(err, cap, job_cancelled(j) ? "error.cancelled" : "error.download_failed");
        return -1;
    }
    if (fs_size(tmp) > (int64_t)PAYLOAD_MAX_BYTES) {
        unlink(tmp);
        str_copy(err, cap, "error.too_large");
        return -1;
    }
    return 0;
}

int payloads_fetch(job *j, const char *url, const char *sha, const char *dst, char *err, size_t cap)
{
    char tmp[PS5T_PATH_MAX], got[65];
    pl_source *s = calloc(1, sizeof(*s));
    if (!s) {
        str_copy(err, cap, "error.out_of_memory");
        return -1;
    }
    snprintf(tmp, sizeof(tmp), "%s.part", dst);
    str_copy(s->type, sizeof(s->type), "url");
    str_copy(s->latest_url, sizeof(s->latest_url), url);
    job_progress(j, 20, "job.downloading", NULL);
    int rc = download(s, tmp, j, err, cap);
    free(s);
    if (rc != 0)
        return -1;
    int same = sha256_file_hex(tmp, got) == 0 && strcasecmp(got, sha) == 0;
    if (same && fs_rename(tmp, dst) == 0)
        return 0;
    unlink(tmp);
    str_copy(err, cap, same ? "error.io" : "error.checksum_mismatch");
    return -1;
}

typedef struct {
    char link[1024];
    char file[128];
} add_arg;

#define ADD_FILES_MAX 40

static const char *listed_name(const jval *rel, const char **names, int *n)
{
    *n = 0;
    const jval *assets = json_get(rel, "assets");
    for (const jval *a = assets ? assets->child : NULL; a && *n < ADD_FILES_MAX; a = a->next) {
        const char *name = json_str(a, "name", "");
        if (!is_sidecar(name) && source_file_rank(name) > 0)
            names[(*n)++] = name;
    }
    return *n > 0 ? names[0] : NULL;
}

static const jval *usable_release(const jval *o, int *pre)
{
    const char *names[ADD_FILES_MAX];
    int n;
    *pre = 0;
    if (o->t != J_ARR) {
        *pre = json_bool(o, "prerelease", 0);
        return listed_name(o, names, &n) ? o : NULL;
    }
    for (const jval *r = o->child; r; r = r->next) {
        if (json_bool(r, "draft", 0) || json_bool(r, "prerelease", 0))
            continue;
        if (listed_name(r, names, &n))
            return r;
        break;
    }
    *pre = 1;
    for (const jval *r = o->child; r; r = r->next)
        if (!json_bool(r, "draft", 0) && listed_name(r, names, &n))
            return r;
    return NULL;
}

static void choices_json(sbuf *res, const char *const *names, int n)
{
    int top = 0;
    for (int i = 0; i < n; i++)
        if (source_file_rank(names[i]) > top)
            top = source_file_rank(names[i]);
    sb_puts(res, "{\"choose\":[");
    for (int i = 0, k = 0; i < n; i++) {
        if (source_file_rank(names[i]) != top)
            continue;
        if (k++)
            sb_putc(res, ',');
        sb_json_str(res, names[i]);
    }
    sb_puts(res, "]}");
}

static int find_file(pl_source *s, const source_link *l, const char *file, job *j, sbuf *res, char *err, size_t cap)
{
    sbuf url;
    sb_init(&url);
    if (l->tag[0]) {
        sb_printf(&url, "%s/repos/%s/releases/tags/", github_api_base(), l->repo);
        url_encode(&url, l->tag);
    } else {
        sb_printf(&url, "%s/repos/%s/releases?per_page=10", github_api_base(), l->repo);
    }
    int status;
    jval *o = gh_get(url.p, j, &status, err, cap);
    sb_free(&url);
    if (!o)
        return -1;
    const char *names[ADD_FILES_MAX];
    int n = 0, at = -1;
    const jval *rel = usable_release(o, &s->prerelease);
    if (rel)
        listed_name(rel, names, &n);
    if (file[0]) {
        for (int i = 0; i < n; i++)
            if (strcmp(names[i], file) == 0)
                at = i;
    } else if (n > 0) {
        at = source_file_pick(names, n, l->repo);
    }
    int rc = -1;
    if (at >= 0) {
        source_file_pattern(names[at], json_str(rel, "tag_name", ""), s->asset, sizeof(s->asset));
        if (pick_asset(s, rel) != 0 || strcmp(s->latest_name, names[at]) != 0) {
            str_copy(s->asset, sizeof(s->asset), names[at]);
            pick_asset(s, rel);
        }
        rc = 0;
    } else if (at == -2) {
        choices_json(res, names, n);
        rc = 1;
    } else {
        str_copy(err, cap, "error.no_payload_file");
    }
    json_free(o);
    return rc;
}

static int same_link(const pl_source *a, const pl_source *b)
{
    if (strcmp(a->type, "url") == 0 || strcmp(b->type, "url") == 0)
        return strcmp(a->type, b->type) == 0 && strcmp(a->url, b->url) == 0;
    return strcasecmp(a->repo, b->repo) == 0 && strcmp(a->type, b->type) == 0 && glob_match(a->asset, b->latest_name);
}

static int add_locked(pl_source *s, const pl_source *defs, int nd, char *err, size_t cap)
{
    for (int i = 0; i < g_nsrc; i++)
        if (same_link(&g_src[i], s)) {
            str_copy(err, cap, "error.already_listed");
            return -1;
        }
    if (g_nsrc >= MAX_SOURCES) {
        str_copy(err, cap, "error.sources_full");
        return -1;
    }
    int known = 0, twice = 0;
    for (int i = 0; i < nd && !known; i++) {
        int taken = !same_link(&defs[i], s);
        for (int k = 0; k < g_nsrc && !taken; k++)
            taken = strcmp(g_src[k].id, defs[i].id) == 0;
        if (taken)
            continue;
        pl_source d = defs[i];
        str_copy(d.latest, sizeof(d.latest), s->latest);
        str_copy(d.latest_url, sizeof(d.latest_url), s->latest_url);
        str_copy(d.latest_digest, sizeof(d.latest_digest), s->latest_digest);
        str_copy(d.latest_name, sizeof(d.latest_name), s->latest_name);
        str_copy(d.latest_date, sizeof(d.latest_date), s->latest_date);
        d.latest_size = s->latest_size;
        *s = d;
        known = 1;
    }
    for (int i = 0; i < g_nsrc; i++)
        twice |= strcasecmp(g_src[i].name, s->name) == 0;
    if (!known && twice && s->latest_name[0]) {
        str_copy_utf8(s->name, sizeof(s->name), s->latest_name);
        char *dot = strrchr(s->name, '.');
        if (dot && dot != s->name)
            *dot = 0;
    }
    for (int nth = 1; !known; nth++) {
        char dir[PS5T_PATH_MAX];
        source_link_id(s->name, nth, s->id, sizeof(s->id));
        dir_for(s->id, dir, sizeof(dir));
        int used = fs_is_dir(dir);
        for (int i = 0; i < g_nsrc && !used; i++)
            used = strcmp(g_src[i].id, s->id) == 0;
        for (int i = 0; i < nd && !used; i++)
            used = strcmp(defs[i].id, s->id) == 0;
        if (!used)
            break;
        if (nth == 999) {
            str_copy(err, cap, "error.duplicate_payload_id");
            return -1;
        }
    }
    settle_role(s);
    load_meta_locked(s);
    s->checked = now_unix();
    g_src[g_nsrc++] = *s;
    if (save_sources_locked() != 0) {
        g_nsrc--;
        str_copy(err, cap, "error.save_failed");
        return -1;
    }
    return 0;
}

static int add_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    const add_arg *a = arg;
    source_link l;
    int rc = source_link_parse(a->link, &l);
    if (rc != 0) {
        str_copy(err, cap, rc == -2 ? "error.no_payload_file" : "error.invalid_source");
        return -1;
    }
    job_progress(j, 20, "job.checking", l.name);
    pl_source *s = calloc(1 + MAX_SOURCES, sizeof(*s));
    if (!s) {
        str_copy(err, cap, "error.out_of_memory");
        return -1;
    }
    str_copy(s->type, sizeof(s->type), l.repo[0] ? "github" : "url");
    str_copy(s->kind, sizeof(s->kind), "payload");
    str_copy(s->name, sizeof(s->name), l.name);
    str_copy(s->repo, sizeof(s->repo), l.repo);
    str_copy(s->artifact, sizeof(s->artifact), "Payload");
    str_copy(s->asset, sizeof(s->asset), "*.elf");
    str_copy(s->url, sizeof(s->url), l.url);
    str_copy(s->web_path, sizeof(s->web_path), "/");
    rc = l.repo[0] ? find_file(s, &l, a->file[0] ? a->file : l.file, j, res, err, cap) : resolve_latest(s, NULL, j, err, cap);
    if (rc == 0 && job_cancelled(j)) {
        str_copy(err, cap, "error.cancelled");
        rc = -1;
    }
    if (rc == 0) {
        int nd = build_defaults(s + 1);
        pthread_mutex_lock(&g_lock);
        rc = add_locked(s, s + 1, nd, err, cap);
        pthread_mutex_unlock(&g_lock);
        if (rc == 0) {
            sb_puts(res, "{\"id\":");
            sb_json_str(res, s->id);
            sb_puts(res, ",\"name\":");
            sb_json_str(res, s->name);
            sb_putc(res, '}');
        }
    }
    free(s);
    return rc < 0 ? -1 : 0;
}

static int is_elf(const char *path)
{
    unsigned char m[4] = {0};
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    size_t n = fread(m, 1, 4, f);
    fclose(f);
    return n == 4 && m[0] == 0x7f && m[1] == 'E' && m[2] == 'L' && m[3] == 'F';
}

static int is_elf64(const char *path)
{
    unsigned char m[20] = {0};
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    size_t n = fread(m, 1, sizeof(m), f);
    fclose(f);
    return n == sizeof(m) && m[0] == 0x7f && m[1] == 'E' && m[2] == 'L' && m[3] == 'F' && m[4] == 2 &&
           (m[5] == 1 || m[5] == 2) && m[6] == 1;
}

static int unpack_payload(const pl_source *s, const char *tmp, const char *dir, char *name, size_t ncap, char *err,
                          size_t cap)
{
    if (is_elf(tmp)) {
        if (is_elf64(tmp))
            return 0;
        str_copy(err, cap, "error.not_payload");
        return -1;
    }
    if (!arc_is_archive(tmp)) {
        str_copy(err, cap, "error.not_payload");
        return -1;
    }
    char out[PS5T_PATH_MAX], matched[PS5T_PATH_MAX] = "";
    snprintf(out, sizeof(out), "%s/unpack.tmp", dir);
    const char *member = from_release_zip(s) ? s->asset : s->member;
    const char *pats[3] = {member[0] ? member : "*.elf", member[0] ? NULL : "*.bin", NULL};
    int wrong = 0;
    for (int i = 0; pats[i]; i++) {
        if (arc_extract_member(tmp, pats[i], out, matched, sizeof(matched), PAYLOAD_MAX_BYTES) != 0)
            continue;
        if (!is_elf64(out)) {
            unlink(out);
            wrong = 1;
            continue;
        }
        if (fs_rename(out, tmp) != 0) {
            unlink(out);
            str_copy(err, cap, "error.io");
            return -1;
        }
        const char *b = strrchr(matched, '/');
        str_copy(name, ncap, b ? b + 1 : matched);
        return 0;
    }
    str_copy(err, cap, wrong ? "error.not_payload" : "error.member_not_found");
    return -1;
}

static int dest_dirs(const char *dest, char out[][PS5T_PATH_MAX], char norms[][PS5T_PATH_MAX], int max)
{
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    if (dest_policy(dest, norm, sizeof(norm)) != 0)
        return -1;
    char *slash = strrchr(norm, '/');
    if (!strpbrk(slash + 1, "*?[")) {
        ps5t_path(real, sizeof(real), "%s", norm);
        if (fs_mkdirs(real, 0777) != 0)
            return 0;
        str_copy(out[0], PS5T_PATH_MAX, real);
        str_copy(norms[0], PS5T_PATH_MAX, norm);
        return 1;
    }
    char pat[256];
    str_copy(pat, sizeof(pat), slash + 1);
    *slash = 0;
    const char *pnorm = norm[0] ? norm : "";
    ps5t_path(real, sizeof(real), "%s", pnorm[0] ? pnorm : "/");
    DIR *d = opendir(real);
    if (!d)
        return 0;
    int n = 0;
    struct dirent *de;
    while (n < max && (de = readdir(d))) {
        if (de->d_name[0] == '.' || !glob_match(pat, de->d_name))
            continue;
        char cn[PS5T_PATH_MAX];
        if (snprintf(cn, sizeof(cn), "%s/%s", pnorm, de->d_name) >= (int)sizeof(cn) || !dest_target_ok(cn))
            continue;
        ps5t_path(out[n], PS5T_PATH_MAX, "%s", cn);
        str_copy(norms[n], PS5T_PATH_MAX, cn);
        if (fs_is_dir(out[n]))
            n++;
    }
    closedir(d);
    return n;
}

typedef struct {
    const char *member;
} member_filter;

static int member_allow(const char *rel, void *ctx)
{
    const member_filter *m = ctx;
    if (!m->member || !m->member[0])
        return 1;
    const char *b = strrchr(rel, '/');
    return glob_match(m->member, b ? b + 1 : rel) || glob_match(m->member, rel);
}

typedef struct {
    char **rels;
    int n;
    int cap;
} rel_list;

static int rel_add(rel_list *l, const char *rel)
{
    if (l->n == l->cap) {
        int nc = l->cap ? l->cap * 2 : 32;
        char **nr = realloc(l->rels, sizeof(*nr) * (size_t)nc);
        if (!nr)
            return -1;
        l->rels = nr;
        l->cap = nc;
    }
    l->rels[l->n] = strdup(rel);
    if (!l->rels[l->n])
        return -1;
    l->n++;
    return 0;
}

static void rel_free(rel_list *l)
{
    for (int i = 0; i < l->n; i++)
        free(l->rels[i]);
    free(l->rels);
    memset(l, 0, sizeof(*l));
}

static int collect_files(const char *base, const char *rel, rel_list *out, int depth)
{
    char full[PS5T_PATH_MAX];
    if (snprintf(full, sizeof(full), "%s%s%s", base, rel[0] ? "/" : "", rel) >= (int)sizeof(full) || depth > 32)
        return -1;
    DIR *d = opendir(full);
    if (!d)
        return -1;
    int rc = 0;
    struct dirent *de;
    while (rc == 0 && (de = readdir(d))) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
            continue;
        char crel[PS5T_PATH_MAX], cfull[PS5T_PATH_MAX];
        if (snprintf(crel, sizeof(crel), "%s%s%s", rel, rel[0] ? "/" : "", de->d_name) >= (int)sizeof(crel)) {
            rc = -1;
            break;
        }
        snprintf(cfull, sizeof(cfull), "%s/%s", base, crel);
        struct stat st;
        if (lstat(cfull, &st) != 0) {
            rc = -1;
        } else if (S_ISDIR(st.st_mode)) {
            rc = collect_files(base, crel, out, depth + 1);
        } else if (S_ISREG(st.st_mode)) {
            rc = rel_add(out, crel);
        }
    }
    closedir(d);
    return rc;
}

static int parent_dirs(const char *path)
{
    char parent[PS5T_PATH_MAX];
    str_copy(parent, sizeof(parent), path);
    char *slash = strrchr(parent, '/');
    if (!slash)
        return 0;
    *slash = 0;
    return fs_mkdirs(parent, 0777);
}

typedef struct {
    char stage[PS5T_PATH_MAX];
    char old[PS5T_PATH_MAX];
    rel_list files;
    unsigned char *had_old;
    int placed;
} stage_set;

static void stage_paths(const char *dest, const char *id, stage_set *st)
{
    snprintf(st->stage, sizeof(st->stage), "%s/.ps5t-stage-%s", dest, id);
    snprintf(st->old, sizeof(st->old), "%s/.ps5t-old-%s", dest, id);
}

static int commit_stage(const char *dest, stage_set *st)
{
    st->had_old = calloc((size_t)(st->files.n ? st->files.n : 1), 1);
    if (!st->had_old)
        return -1;
    for (; st->placed < st->files.n; st->placed++) {
        const char *rel = st->files.rels[st->placed];
        char live[PS5T_PATH_MAX], staged[PS5T_PATH_MAX], old[PS5T_PATH_MAX];
        snprintf(live, sizeof(live), "%s/%s", dest, rel);
        snprintf(staged, sizeof(staged), "%s/%s", st->stage, rel);
        snprintf(old, sizeof(old), "%s/%s", st->old, rel);
        struct stat sb;
        if (lstat(live, &sb) == 0) {
            if (!S_ISREG(sb.st_mode) || parent_dirs(old) != 0 || fs_rename(live, old) != 0)
                return -1;
            st->had_old[st->placed] = 1;
        }
        if (parent_dirs(live) != 0 || fs_rename(staged, live) != 0) {
            if (st->had_old[st->placed] && fs_rename(old, live) == 0)
                st->had_old[st->placed] = 0;
            return -1;
        }
    }
    return 0;
}

static int undo_stage(const char *dest, stage_set *st)
{
    int bad = 0;
    for (int i = st->placed - 1; i >= 0; i--) {
        const char *rel = st->files.rels[i];
        char live[PS5T_PATH_MAX], staged[PS5T_PATH_MAX], old[PS5T_PATH_MAX];
        snprintf(live, sizeof(live), "%s/%s", dest, rel);
        snprintf(staged, sizeof(staged), "%s/%s", st->stage, rel);
        snprintf(old, sizeof(old), "%s/%s", st->old, rel);
        if (fs_rename(live, staged) != 0 || (st->had_old && st->had_old[i] && fs_rename(old, live) != 0)) {
            log_msg("payloads: could not restore %s, originals kept in %s", live, st->old);
            bad = 1;
        }
    }
    st->placed = 0;
    return bad;
}

static int install_files(const pl_source *s, const char *file, const char *name, job *j, uint64_t *count, char *err,
                         size_t cap)
{
    char (*dirs)[PS5T_PATH_MAX] = malloc(sizeof(*dirs) * 8);
    char (*norms)[PS5T_PATH_MAX] = malloc(sizeof(*norms) * 8);
    stage_set *sets = calloc(8, sizeof(stage_set));
    if (!dirs || !norms || !sets) {
        free(dirs);
        free(norms);
        free(sets);
        str_copy(err, cap, "error.out_of_memory");
        return -1;
    }
    int n = dest_dirs(s->dest, dirs, norms, 8);
    if (n <= 0) {
        free(dirs);
        free(norms);
        free(sets);
        str_copy(err, cap, n < 0 ? "error.dest_not_allowed" : "error.dest_not_found");
        return -1;
    }
    int64_t fsize = fs_size(file);
    uint64_t need = fsize > 0 ? (uint64_t)fsize : 0;
    int archive = !is_elf(file) && arc_is_archive(file);
    member_filter mf = {s->member};
    arc_opts o;
    memset(&o, 0, sizeof(o));
    o.cancel = job_cancel_flag(j);
    o.flatten = s->member[0] != 0;
    o.max_bytes = PAYLOAD_MAX_BYTES;
    o.max_entries = PAYLOAD_MAX_ENTRIES;
    int rc = 0;
    *count = 0;
    for (int i = 0; i < n && rc == 0; i++) {
        stage_set *st = &sets[i];
        stage_paths(dirs[i], s->id, st);
        if (!fs_space_ok(dirs[i], need, space_margin(norms[i]))) {
            st->stage[0] = 0;
            rc = -1;
            str_copy(err, cap, "error.no_space");
            break;
        }
        fs_remove_tree(st->stage);
        fs_remove_tree(st->old);
        if (fs_mkdirs(st->stage, 0755) != 0) {
            rc = -1;
            str_copy(err, cap, "error.io");
            break;
        }
        if (archive) {
            uint64_t c = 0;
            rc = arc_extract(file, st->stage, member_allow, &mf, &o, &c, err, cap);
        } else {
            char dst[PS5T_PATH_MAX];
            snprintf(dst, sizeof(dst), "%s/%s", st->stage, name[0] ? name : "download");
            rc = fs_copy(file, dst, 0644);
            if (rc != 0)
                str_copy(err, cap, "error.io");
        }
        if (rc == 0 && collect_files(st->stage, "", &st->files, 0) != 0) {
            rc = -1;
            str_copy(err, cap, "error.io");
        }
        if (rc == 0 && st->files.n == 0) {
            rc = -1;
            str_copy(err, cap, "error.member_not_found");
        }
        if (rc == 0 && job_cancelled(j)) {
            rc = -1;
            str_copy(err, cap, "error.cancelled");
        }
    }
    int committed = 0, stuck = 0;
    if (rc == 0) {
        for (; committed < n; committed++)
            if (commit_stage(dirs[committed], &sets[committed]) != 0)
                break;
        if (committed < n) {
            for (int i = committed; i >= 0; i--)
                stuck |= undo_stage(dirs[i], &sets[i]);
            rc = -1;
            str_copy(err, cap, "error.io");
        }
    }
    for (int i = 0; i < n; i++) {
        if (sets[i].stage[0] && !stuck) {
            fs_remove_tree(sets[i].stage);
            fs_remove_tree(sets[i].old);
        }
        if (rc == 0)
            *count += (uint64_t)sets[i].files.n;
        rel_free(&sets[i].files);
        free(sets[i].had_old);
    }
    free(dirs);
    free(norms);
    free(sets);
    return rc;
}

static void store_versions(const char *id, const pl_version *cur, const pl_version *prev, int pinned)
{
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_nsrc; i++)
        if (strcmp(g_src[i].id, id) == 0) {
            g_src[i].current = *cur;
            g_src[i].previous = *prev;
            g_src[i].pinned = pinned;
        }
    pthread_mutex_unlock(&g_lock);
}

static int sweepable(const char *name)
{
    static const char *const fixed[] = {"download.tmp", "unpack.tmp", "unpack.tmp.part", "swap.tmp", NULL};
    for (int i = 0; fixed[i]; i++)
        if (strcmp(name, fixed[i]) == 0)
            return 1;
    return strncmp(name, "v-", 2) == 0 || strncmp(name, "current.", 8) == 0 || strncmp(name, "previous.", 9) == 0;
}

static void sweep_dir(const char *id, const pl_version *cur, const pl_version *prev)
{
    char dir[PS5T_PATH_MAX];
    dir_for(id, dir, sizeof(dir));
    DIR *d = opendir(dir);
    if (!d)
        return;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (!sweepable(de->d_name) || strcmp(de->d_name, cur->file) == 0 || strcmp(de->d_name, prev->file) == 0)
            continue;
        char path[PS5T_PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
        struct stat st;
        if (lstat(path, &st) == 0 && !S_ISDIR(st.st_mode))
            unlink(path);
    }
    closedir(d);
}

static int console_target(const pl_source *s, char *path, size_t cap, char *ver, size_t vcap)
{
    char prod[64];
    const kstuff_rule *rule = setup_kstuff(plat_firmware());
    if (rule && strcmp(s->group, g_setup_order.then) == 0 && !setup_kstuff_fits(rule, s->id))
        return -1;
    if (console_copy_of(s, path, cap, ver, vcap, prod, sizeof(prod)) == 0)
        return 0;
    if (!s->group[0])
        return -1;
    pthread_mutex_lock(&g_lock);
    int n = g_nsrc;
    pl_source *mem = malloc(sizeof(pl_source) * (size_t)(n ? n : 1));
    int m = 0;
    for (int i = 0; mem && i < n; i++)
        if (strcmp(g_src[i].group, s->group) == 0 && strcmp(g_src[i].id, s->id) != 0)
            mem[m++] = g_src[i];
    pthread_mutex_unlock(&g_lock);
    int rc = -1;
    for (int i = 0; i < m && rc != 0; i++)
        rc = console_copy_of(&mem[i], path, cap, ver, vcap, prod, sizeof(prod));
    free(mem);
    return rc;
}

static int place_on_console(const pl_source *s, const char *file, int force, char *placed, size_t pcap, char *pending,
                            size_t ncap)
{
    placed[0] = 0;
    pending[0] = 0;
    ps5t_config c;
    config_get(&c);
    if ((!force && !c.autoload_sync) || strcmp(s->kind, "files") == 0 || strcmp(s->id, SELF_ID) == 0)
        return 0;
    char path[PS5T_PATH_MAX], ver[48], have[65], want[65];
    if (console_target(s, path, sizeof(path), ver, sizeof(ver)) != 0)
        return 0;
    if (console_sha(path, have) == 0 && sha256_file_hex(file, want) == 0 && strcmp(have, want) == 0)
        return 0;
    if (s->kernel && !force) {
        str_copy(pending, ncap, path);
        return 0;
    }
    char real[PS5T_PATH_MAX], tmp[PS5T_PATH_MAX + 8], bak[PS5T_PATH_MAX + 64], tag[48];
    ps5t_path(real, sizeof(real), "%s", path);
    size_t k = 0;
    for (const char *p = ver; *p && k + 1 < sizeof(tag); p++)
        tag[k++] = isalnum((unsigned char)*p) || *p == '.' || *p == '-' || *p == '_' ? *p : '_';
    tag[k] = 0;
    if (tag[0])
        snprintf(bak, sizeof(bak), "%s.%s.bak", real, tag);
    else
        snprintf(bak, sizeof(bak), "%s.bak", real);
    snprintf(tmp, sizeof(tmp), "%s.part", real);
    if (fs_copy(file, tmp, 0755) != 0) {
        unlink(tmp);
        log_msg("payloads: could not stage %s", path);
        return -1;
    }
    struct stat st;
    int backed = lstat(bak, &st) != 0 && fs_rename(real, bak) == 0;
    if (fs_rename(tmp, real) != 0) {
        unlink(tmp);
        if (backed)
            fs_rename(bak, real);
        log_msg("payloads: could not replace %s", path);
        return -1;
    }
    str_copy(placed, pcap, path);
    return 1;
}

static void restart_path(char *out, size_t cap)
{
    config_path(out, cap, "restart-pending.json");
}

static void mark_restart(const char *id)
{
    int console = strcmp(id, SELF_ID) != 0;
    pthread_mutex_lock(&g_lock);
    if (console)
        g_restart_console = 1;
    else
        g_restart_self = 1;
    pthread_mutex_unlock(&g_lock);
    int64_t boot = plat_boot_time();
    if (console && boot > 0) {
        char path[PS5T_PATH_MAX], text[48];
        restart_path(path, sizeof(path));
        int n = snprintf(text, sizeof(text), "{\"boot\":%lld}", (long long)boot);
        if (fs_write_atomic(path, text, (size_t)n, 0644) != 0)
            log_msg("payloads: restart notice not saved");
    }
    changes_bump(CH_PAYLOADS);
}

static int restart_pending_saved(void)
{
    char path[PS5T_PATH_MAX];
    restart_path(path, sizeof(path));
    char *text = NULL;
    size_t len = 0;
    if (fs_read_all(path, &text, &len, 4096) != 0)
        return 0;
    jval *o = json_parse(text, len);
    free(text);
    int same = plat_same_boot((int64_t)json_num(o, "boot", 0), plat_boot_time());
    json_free(o);
    if (!same)
        unlink(path);
    return same;
}

static int pin_for(const char *id, const char *want, const char *resolved, job *j)
{
    if (!want || !want[0])
        return 0;
    pl_source t;
    if (get_source(id, &t) != 0)
        return 1;
    char e[64] = "";
    if (resolve_latest(&t, NULL, j, e, sizeof(e)) != 0)
        return 1;
    put_latest(&t);
    return strcmp(t.latest, resolved) != 0;
}

static int idle_daemon(const pl_source *s)
{
    int pid;
    return is_role(s, "daemon") && s->nprocs > 0 && source_pids(s, &pid, 1) == 0;
}

static void settle_change(const pl_source *s, const char *file, job *j, sbuf *res)
{
    int synced = autoload_after_change(s);
    int self = strcmp(s->id, SELF_ID) == 0;
    char placed_at[PS5T_PATH_MAX], pending[PS5T_PATH_MAX];
    int swapped = place_on_console(s, file, 0, placed_at, sizeof(placed_at), pending, sizeof(pending)) > 0;
    int live = self ? 0 : reload_live(s, j);
    int restart = self || live < 0 || (swapped && live == 0 && !idle_daemon(s));
    if (restart)
        mark_restart(s->id);
    sb_printf(res, "{\"restart\":\"%s\",\"autoload_synced\":%s,\"reloaded\":%s,\"reboot\":%s,\"autoload_held\":%s,\"console_copy\":",
              self ? "self" : restart ? "console" : "", synced ? "true" : "false", live > 0 ? "true" : "false", live < 0 ? "true" : "false",
              autoload_held(s->id) ? "true" : "false");
    sb_json_str(res, placed_at);
    sb_puts(res, ",\"console_pending\":");
    sb_json_str(res, pending);
}

static int do_update(job *j, const char *id, const char *want, int quiet, sbuf *res, char *err, size_t cap)
{
    pl_source s;
    if (get_source(id, &s) != 0) {
        str_copy(err, cap, "error.not_found");
        return -1;
    }
    job_progress(j, 5, "job.checking", s.name);
    int explicit_version = want && want[0];
    int rc = resolve_latest(&s, want, j, err, cap);
    if (!explicit_version)
        put_latest(&s);
    if (rc != 0)
        return -1;
    int pinned = pin_for(s.id, want, s.latest, j);
    char dir[PS5T_PATH_MAX], tmp[PS5T_PATH_MAX];
    dir_for(s.id, dir, sizeof(dir));
    if (fs_mkdirs(dir, 0755) != 0) {
        str_copy(err, cap, "error.io");
        return -1;
    }
    snprintf(tmp, sizeof(tmp), "%s/download.tmp", dir);
    job_progress(j, 20, "job.downloading", s.name);
    if (download(&s, tmp, j, err, cap) != 0)
        return -1;
    char sha[65];
    int64_t size = fs_size(tmp);
    if (sha256_file_hex(tmp, sha) != 0 || size <= 0) {
        unlink(tmp);
        str_copy(err, cap, "error.io");
        return -1;
    }
    if (s.latest_digest[0] && strcasecmp(s.latest_digest, sha) != 0) {
        unlink(tmp);
        str_copy(err, cap, "error.checksum_mismatch");
        return -1;
    }
    int files = strcmp(s.kind, "files") == 0;
    char name[128];
    str_copy(name, sizeof(name), s.latest_name);
    if (!files) {
        job_progress(j, 70, "job.extracting", s.name);
        if (unpack_payload(&s, tmp, dir, name, sizeof(name), err, cap) != 0) {
            unlink(tmp);
            return -1;
        }
        if (sha256_file_hex(tmp, sha) != 0) {
            unlink(tmp);
            str_copy(err, cap, "error.io");
            return -1;
        }
        size = fs_size(tmp);
    }
    if (job_cancelled(j)) {
        unlink(tmp);
        str_copy(err, cap, "error.cancelled");
        return -1;
    }
    if (s.current.file[0] && strcmp(sha, s.current.sha256) == 0) {
        unlink(tmp);
        pl_version cv = s.current;
        str_copy(cv.version, sizeof(cv.version), s.latest);
        if ((strcmp(s.current.version, s.latest) != 0 || pinned != s.pinned) &&
            save_meta(s.id, &cv, &s.previous, pinned) == 0)
            store_versions(s.id, &cv, &s.previous, pinned);
        sb_puts(res, "{\"changed\":false,\"sha256\":");
        sb_json_str(res, sha);
        sb_printf(res, ",\"pinned\":%s}", pinned ? "true" : "false");
        return 0;
    }
    job_progress(j, 85, "job.installing", s.name);
    const char *ext = files ? ".dl" : ext_of(name[0] ? name : strcmp(s.type, "url") == 0 ? s.url : s.asset);
    uint64_t placed = 0;
    if (files && install_files(&s, tmp, name, j, &placed, err, cap) != 0) {
        unlink(tmp);
        return -1;
    }
    pl_version nv;
    memset(&nv, 0, sizeof(nv));
    str_copy(nv.version, sizeof(nv.version), s.latest);
    str_copy(nv.sha256, sizeof(nv.sha256), sha);
    str_copy(nv.name, sizeof(nv.name), name);
    nv.size = size;
    nv.installed = now_unix();
    snprintf(nv.file, sizeof(nv.file), "v-%.16s%s", sha, ext);
    pl_version pv = s.current;
    char fin[PS5T_PATH_MAX];
    snprintf(fin, sizeof(fin), "%s/%s", dir, nv.file);
    if (pv.file[0] && !version_present(dir, &pv))
        memset(&pv, 0, sizeof(pv));
    if (fs_rename(tmp, fin) != 0) {
        unlink(tmp);
        str_copy(err, cap, "error.io");
        return -1;
    }
    if (save_meta(s.id, &nv, &pv, pinned) != 0) {
        if (strcmp(nv.file, s.previous.file) != 0)
            unlink(fin);
        str_copy(err, cap, "error.io");
        return -1;
    }
    store_versions(s.id, &nv, &pv, pinned);
    sweep_dir(s.id, &nv, &pv);
    settle_change(&s, fin, j, res);
    sb_putc(res, ',');
    sb_puts(res, "\"changed\":true,\"sha256\":");
    sb_json_str(res, sha);
    sb_printf(res, ",\"files\":%llu,\"pinned\":%s}", (unsigned long long)placed, pinned ? "true" : "false");
    i18n_arg args[] = {{"name", s.name}, {"version", s.latest}};
    i18n_notify(NOTE_PAYLOADS, quiet ? "notify.payload_auto_updated" : "notify.payload_updated", args, 2);
    return 0;
}

typedef struct {
    char id[32];
    char version[96];
} update_arg;

static int update_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    const update_arg *a = arg;
    return do_update(j, a->id, a->version, 0, res, err, cap);
}

static int version_newer(const char *a, const char *b)
{
    while (*a == 'v' || *a == 'V')
        a++;
    while (*b == 'v' || *b == 'V')
        b++;
    while (*a || *b) {
        char *ea, *eb;
        long x = strtol(a, &ea, 10);
        long y = strtol(b, &eb, 10);
        if ((*a && ea == a) || (*b && eb == b) || (*ea && *ea != '.') || (*eb && *eb != '.'))
            return 0;
        if (x != y)
            return x > y;
        a = *ea ? ea + 1 : ea;
        b = *eb ? eb + 1 : eb;
    }
    return 0;
}

static int auto_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    (void)arg;
    pthread_mutex_lock(&g_lock);
    int n = 0, mask[MAX_SOURCES];
    char ids[MAX_SOURCES][32];
    shown_mask_locked(mask);
    for (int i = 0; i < g_nsrc; i++)
        if (mask[i] && g_src[i].auto_update && (g_src[i].current.file[0] || strcmp(g_src[i].id, SELF_ID) == 0) && !g_src[i].pinned)
            str_copy(ids[n++], sizeof(ids[0]), g_src[i].id);
    pthread_mutex_unlock(&g_lock);
    int updated = 0, failed = 0, pinned = 0;
    for (int i = 0; i < n; i++) {
        if (job_cancelled(j)) {
            str_copy(err, cap, "error.cancelled");
            return -1;
        }
        pl_source s;
        char e[64] = "";
        if (get_source(ids[i], &s) != 0)
            continue;
        if (s.pinned) {
            pinned++;
            continue;
        }
        int rc = resolve_latest(&s, NULL, j, e, sizeof(e));
        put_latest(&s);
        if (rc != 0) {
            failed++;
            continue;
        }
        int same = strcmp(s.latest, s.current.version) == 0;
        if (strcmp(s.id, SELF_ID) == 0 ? (same && s.latest_actions) || !version_newer(s.latest, PS5T_VERSION) : same)
            continue;
        sbuf r;
        sb_init(&r);
        if (do_update(j, s.id, NULL, 1, &r, e, sizeof(e)) == 0) {
            updated++;
            if (strcmp(s.id, SELF_ID) == 0 && r.p && strstr(r.p, "\"changed\":true")) {
                pthread_mutex_lock(&g_lock);
                g_self_auto_updated = 1;
                pthread_cond_signal(&g_cond);
                pthread_mutex_unlock(&g_lock);
            }
        } else {
            failed++;
        }
        sb_free(&r);
    }
    if (job_cancelled(j)) {
        str_copy(err, cap, "error.cancelled");
        return -1;
    }
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_nsrc; i++)
        if (g_src[i].auto_update && g_src[i].current.file[0] && g_src[i].pinned)
            pinned++;
    pthread_mutex_unlock(&g_lock);
    sb_printf(res, "{\"updated\":%d,\"failed\":%d,\"pinned\":%d}", updated, failed, pinned);
    if (failed && !updated) {
        str_copy(err, cap, "error.check_failed");
        return -1;
    }
    return 0;
}

#define VERSION_NOTES_MAX 1500

static void json_notes(sbuf *res, const char *body)
{
    size_t n = strlen(body);
    if (n > VERSION_NOTES_MAX) {
        n = VERSION_NOTES_MAX;
        while (n > 0 && ((unsigned char)body[n] & 0xC0) == 0x80)
            n--;
    }
    char *cut = malloc(n + 1);
    if (!cut) {
        sb_json_str(res, "");
        return;
    }
    memcpy(cut, body, n);
    cut[n] = 0;
    sb_json_str(res, cut);
    free(cut);
}

static const char *run_message(const jval *runs, double id)
{
    const jval *arr = runs ? json_get(runs, "workflow_runs") : NULL;
    for (const jval *r = arr ? arr->child : NULL; r; r = r->next)
        if (json_num(r, "id", -1) == id) {
            const char *m = json_str(json_get(r, "head_commit"), "message", "");
            return m[0] ? m : json_str(r, "display_title", "");
        }
    return "";
}

static int emit_artifacts(sbuf *res, const pl_source *s, const jval *arts, const jval *runs, int prefix, int limit, int *n)
{
    int m = 0;
    for (const jval *it = arts ? arts->child : NULL; it && m < limit; it = it->next) {
        if (!artifact_matches(s, it, NULL))
            continue;
        const jval *run = json_get(it, "workflow_run");
        char v[96], rid[40];
        artifact_version(it, v, sizeof(v));
        snprintf(rid, sizeof(rid), "%s%.0f", prefix ? "run:" : "", json_num(run, "id", 0));
        if ((*n)++)
            sb_putc(res, ',');
        m++;
        sb_puts(res, "{\"version\":");
        sb_json_str(res, v);
        sb_puts(res, ",\"ref\":");
        sb_json_str(res, rid);
        sb_puts(res, ",\"branch\":");
        sb_json_str(res, json_str(run, "head_branch", ""));
        sb_puts(res, ",\"date\":");
        sb_json_str(res, json_str(it, "created_at", ""));
        sb_puts(res, ",\"notes\":");
        json_notes(res, run_message(runs, json_num(run, "id", 0)));
        sb_printf(res, ",\"experimental\":true,\"current\":%s}", strcmp(v, s->current.version) == 0 ? "true" : "false");
    }
    return m;
}

static jval *fetch_runs(const pl_source *s, job *j)
{
    sbuf u;
    sb_init(&u);
    sb_printf(&u, "%s/repos/%s/actions/runs?per_page=60", github_api_base(), s->repo);
    char e[64];
    int status;
    jval *o = gh_get(u.p, j, &status, e, sizeof(e));
    sb_free(&u);
    return o;
}

static int versions_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    const char *id = arg;
    pl_source s;
    if (get_source(id, &s) != 0) {
        str_copy(err, cap, "error.not_found");
        return -1;
    }
    if (strcmp(s.type, "url") == 0) {
        sb_puts(res, "{\"versions\":[]}");
        return 0;
    }
    int actions = strcmp(s.type, "actions") == 0;
    int with_builds = actions || (s.experimental && github_linked());
    job_progress(j, -1, "job.checking", s.name);
    sbuf url;
    sb_init(&url);
    int status;
    jval *rels = NULL, *arts = NULL, *runs = NULL;
    if (!actions) {
        sb_printf(&url, "%s/repos/%s/releases?per_page=30", github_api_base(), s.repo);
        rels = gh_get(url.p, j, &status, err, cap);
        sb_reset(&url);
        if (!rels) {
            sb_free(&url);
            return -1;
        }
    }
    if (with_builds) {
        sb_printf(&url, "%s/repos/%s/actions/artifacts?per_page=100", github_api_base(), s.repo);
        char e[64];
        arts = gh_get(url.p, j, &status, actions ? err : e, actions ? cap : sizeof(e));
        if (!arts && actions) {
            sb_free(&url);
            return -1;
        }
        if (arts)
            runs = fetch_runs(&s, j);
    }
    sb_free(&url);
    sb_puts(res, "{\"versions\":[");
    int n = 0;
    for (const jval *it = rels ? rels->child : NULL; it && n < 30; it = it->next) {
        if (json_bool(it, "draft", 0))
            continue;
        pl_source t = s;
        if (pick_asset(&t, it) != 0)
            continue;
        const char *v = json_str(it, "tag_name", "");
        if (n++)
            sb_putc(res, ',');
        sb_puts(res, "{\"version\":");
        sb_json_str(res, v);
        sb_puts(res, ",\"ref\":");
        sb_json_str(res, v);
        sb_puts(res, ",\"title\":");
        sb_json_str(res, json_str(it, "name", ""));
        sb_puts(res, ",\"date\":");
        sb_json_str(res, json_str(it, "published_at", ""));
        sb_puts(res, ",\"notes\":");
        json_notes(res, json_str(it, "body", ""));
        sb_printf(res, ",\"prerelease\":%s", json_bool(it, "prerelease", 0) ? "true" : "false");
        sb_printf(res, ",\"current\":%s}", strcmp(v, s.current.version) == 0 ? "true" : "false");
    }
    if (arts)
        emit_artifacts(res, &s, json_get(arts, "artifacts"), runs, !actions, actions ? 30 : 15, &n);
    sb_puts(res, "]}");
    json_free(rels);
    json_free(arts);
    json_free(runs);
    err[0] = 0;
    return 0;
}

static int rollback_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    const char *id = arg;
    pl_source s;
    if (get_source(id, &s) != 0 || !s.previous.file[0]) {
        str_copy(err, cap, "error.no_previous");
        return -1;
    }
    char dir[PS5T_PATH_MAX], b[PS5T_PATH_MAX];
    dir_for(s.id, dir, sizeof(dir));
    snprintf(b, sizeof(b), "%s/%s", dir, s.previous.file);
    if (!version_present(dir, &s.previous) || !fs_is_file(b)) {
        str_copy(err, cap, "error.no_previous");
        return -1;
    }
    if (strcmp(s.kind, "files") == 0) {
        uint64_t placed = 0;
        job_progress(j, 50, "job.installing", s.name);
        if (install_files(&s, b, s.previous.name, j, &placed, err, cap) != 0)
            return -1;
    }
    pl_version nc = s.previous, np = s.current;
    if (np.file[0] && !version_present(dir, &np))
        memset(&np, 0, sizeof(np));
    if (save_meta(s.id, &nc, &np, 1) != 0) {
        str_copy(err, cap, "error.io");
        return -1;
    }
    store_versions(s.id, &nc, &np, 1);
    sweep_dir(s.id, &nc, &np);
    if (strcmp(s.id, SELF_ID) == 0 && utimes(b, NULL) != 0)
        log_msg("payloads: %s could not be marked as the newest file", b);
    settle_change(&s, b, j, res);
    sb_putc(res, '}');
    return 0;
}

static int newer_file(const char *a, const char *b)
{
    struct stat sa, sb;
    if (stat(a, &sa) != 0 || !S_ISREG(sa.st_mode) || stat(b, &sb) != 0)
        return 0;
    return sa.st_mtime > sb.st_mtime;
}

int payloads_file(const char *id, char *out, size_t cap)
{
    pl_source s;
    if (get_source(id, &s) == 0 && strcmp(s.kind, "files") == 0)
        return -1;
    int self = strcmp(id, SELF_ID) == 0;
    if (get_source(id, &s) == 0 && s.current.file[0]) {
        char dir[PS5T_PATH_MAX];
        dir_for(id, dir, sizeof(dir));
        snprintf(out, cap, "%s/%s", dir, s.current.file);
        if (fs_is_file(out) && !(self && newer_file(plat_self_elf(), out)))
            return 0;
    }
    if (self && fs_is_file(plat_self_elf())) {
        str_copy(out, cap, plat_self_elf());
        return 0;
    }
    return -1;
}

static int connect_timeout(int fd, const struct sockaddr *sa, socklen_t len, int ms)
{
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) != 0)
        return -1;
    int rc = connect(fd, sa, len);
    if (rc != 0 && errno == EINPROGRESS) {
        struct pollfd pfd = {fd, POLLOUT, 0};
        rc = -1;
        if (poll(&pfd, 1, ms) == 1) {
            int e = 0;
            socklen_t el = sizeof(e);
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &el) == 0 && e == 0)
                rc = 0;
            else if (e)
                errno = e;
        }
    }
    if (rc != 0 || fcntl(fd, F_SETFL, fl) != 0)
        return -1;
    struct timeval tv = {10, 0};
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    return 0;
}

static int elfldr_connect(void)
{
    ps5t_config c;
    config_get(&c);
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    char port[8];
    snprintf(port, sizeof(port), "%d", c.elfldr_port);
    int fd = -1, refused = 0;
    if (getaddrinfo(c.elfldr_host, port, &hints, &res) == 0 && res) {
        fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd >= 0 && connect_timeout(fd, res->ai_addr, res->ai_addrlen, 3000) != 0) {
            refused = errno == ECONNREFUSED;
            close(fd);
            fd = -1;
        }
        freeaddrinfo(res);
    }
    pthread_mutex_lock(&g_lock);
    if (fd >= 0 || refused) {
        elfldr_seen_locked(fd >= 0);
    } else {
        g_next_probe = 0;
        pthread_cond_broadcast(&g_cond);
    }
    pthread_mutex_unlock(&g_lock);
    return fd;
}

static int send_bytes(const char *path, job *j, char *err, size_t cap)
{
    int in = fs_open_regular(path, O_RDONLY, 0);
    struct stat ist;
    if (in < 0 || fstat(in, &ist) != 0 || ist.st_size <= 0 || (uint64_t)ist.st_size > PAYLOAD_MAX_BYTES) {
        if (in >= 0)
            close(in);
        str_copy(err, cap, "error.io");
        return -1;
    }
    int fd = elfldr_connect();
    if (fd < 0) {
        close(in);
        str_copy(err, cap, "error.elfldr_unreachable");
        return -1;
    }
    pthread_mutex_lock(&g_lock);
    g_probe_quiet = now_mono() + SEND_QUIET_SECS;
    pthread_mutex_unlock(&g_lock);
    char *buf = malloc(65536);
    ssize_t r = 0;
    int rc = buf ? 0 : -1;
    while (rc == 0 && (r = read(in, buf, 65536)) > 0) {
        for (ssize_t off = 0; off < r;) {
            ssize_t w = send(fd, buf + off, (size_t)(r - off), MSG_NOSIGNAL);
            if (w < 0) {
                if (errno == EINTR)
                    continue;
                rc = -1;
                break;
            }
            off += w;
        }
    }
    free(buf);
    if (r < 0)
        rc = -1;
    shutdown(fd, SHUT_WR);
    int rejected = 0;
    struct pollfd pfd = {fd, POLLIN, 0};
    if (rc == 0 && poll(&pfd, 1, 1500) == 1) {
        char reply[128];
        ssize_t n = recv(fd, reply, sizeof(reply) - 1, 0);
        if (n > 0) {
            reply[n] = 0;
            rejected = strstr(reply, "[elfldr.elf] Error") || strstr(reply, "[elfldr.elf] Unknown");
        }
    }
    close(fd);
    close(in);
    if (rejected) {
        str_copy(err, cap, "error.elfldr_rejected");
        return -1;
    }
    if (rc != 0)
        str_copy(err, cap, j && job_cancelled(j) ? "error.cancelled" : "error.send_failed");
    return rc;
}

static int send_elf(const char *path, job *j, char *err, size_t cap)
{
    size_t n = strlen(path);
    char step[112];
    snprintf(step, sizeof(step), "start %s", n > 100 ? path + n - 100 : path);
    plat_boot_mark(step);
    int rc = send_bytes(path, j, err, cap);
    plat_boot_mark(rc == 0 ? "started" : "start failed");
    return rc;
}

#define SPAWN_REPLY_MS 15000

static int spawn_by_path(const char *real)
{
    char req[PS5T_PATH_MAX * 3 + 64];
    size_t n = 0;
    n += (size_t)snprintf(req, sizeof(req), "GET ");
    for (const unsigned char *p = (const unsigned char *)real; *p && n + 4 < sizeof(req); p++) {
        if (isalnum(*p) || strchr("/-_.~", *p))
            req[n++] = (char)*p;
        else
            n += (size_t)snprintf(req + n, sizeof(req) - n, "%%%02X", *p);
    }
    int w = snprintf(req + n, sizeof(req) - n, "?pipe=0 HTTP/1.0\r\n\r\n");
    if (w < 0 || (size_t)w >= sizeof(req) - n)
        return -1;
    n += (size_t)w;
    int fd = elfldr_connect();
    if (fd < 0)
        return -1;
    if (send(fd, req, n, MSG_NOSIGNAL) != (ssize_t)n) {
        close(fd);
        return -1;
    }
    shutdown(fd, SHUT_WR);
    char reply[32] = "";
    struct pollfd pfd = {fd, POLLIN, 0};
    int answered = poll(&pfd, 1, SPAWN_REPLY_MS) == 1;
    if (answered) {
        ssize_t got = recv(fd, reply, sizeof(reply) - 1, 0);
        reply[got > 0 ? got : 0] = 0;
    } else {
        log_msg("payloads: the loader is busy and will start %s when it is free", real);
    }
    close(fd);
    return !answered || strncmp(reply, "HTTP/1.1 200", 12) == 0 ? 0 : -1;
}

int payloads_run_file(const char *real, job *j, char *err, size_t cap)
{
    if (spawn_by_path(real) == 0)
        return 0;
    return send_elf(real, j, err, cap);
}

int payloads_restart_self(char *err, size_t cap)
{
    char path[PS5T_PATH_MAX];
    if (payloads_file(SELF_ID, path, sizeof(path)) != 0) {
        str_copy(err, cap, "error.not_installed");
        return -1;
    }
    if (send_elf(path, NULL, err, cap) == 0)
        return 0;
    char version[32], slot[160], fname[64], perr[64] = "";
    if (!pldmgr_present(version, sizeof(version)))
        return -1;
    snprintf(fname, sizeof(fname), "%s%s", SELF_ID, ext_of(path));
    if (pldmgr_install(path, fname, slot, sizeof(slot), perr, sizeof(perr)) != 0 || pldmgr_launch(slot) != 0) {
        str_copy(err, cap, "error.pldmgr");
        return -1;
    }
    err[0] = 0;
    return 0;
}

static void kload_path(char *out, size_t cap)
{
    config_path(out, cap, "kernel-loads.json");
}

static void kload_load_locked(void)
{
    if (g_kload_loaded)
        return;
    g_kload_loaded = 1;
    char path[PS5T_PATH_MAX];
    kload_path(path, sizeof(path));
    char *text = NULL;
    size_t len = 0;
    if (fs_read_all(path, &text, &len, 65536) != 0)
        return;
    jval *o = json_parse(text, len);
    free(text);
    if (plat_same_boot((int64_t)json_num(o, "boot", 0), plat_boot_time())) {
        jval *arr = json_get(o, "sent");
        for (jval *it = arr && arr->t == J_ARR ? arr->child : NULL; it && g_nkload < KLOAD_MAX; it = it->next)
            if (it->t == J_STR && valid_id(it->s))
                str_copy(g_kload[g_nkload++], sizeof(g_kload[0]), it->s);
    }
    json_free(o);
}

int payloads_kernel_sent(const char *family)
{
    pthread_mutex_lock(&g_kload_lock);
    kload_load_locked();
    int seen = 0;
    for (int i = 0; i < g_nkload; i++)
        seen |= strcmp(g_kload[i], family) == 0;
    pthread_mutex_unlock(&g_kload_lock);
    return seen;
}

static int kload_seen(const char *family)
{
    return payloads_kernel_sent(family) || (strcmp(family, "kstuff") == 0 && plat_kstuff_loaded() == 1);
}

int payloads_kernel_loaded(const char *family)
{
    return kload_seen(family);
}

int payloads_kernel_file(const char *base)
{
    char id[32];
    pl_source s;
    launch_id(base, id);
    return kernel_family(base) != NULL || (get_source(id, &s) == 0 && s.kernel);
}

void payloads_ident(const char *path, const char *sha, payload_ident *out)
{
    memset(out, 0, sizeof(*out));
    str_copy(out->sha, sizeof(out->sha), sha);
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    launch_id(base, out->id);
    str_copy_utf8(out->name, sizeof(out->name), base);
    const char *family = kernel_family(base);
    pthread_mutex_lock(&g_lock);
    const pl_source *hit = NULL;
    for (int i = 0; i < g_nsrc && !hit; i++)
        if (strcmp(g_src[i].current.sha256, sha) == 0 || strcmp(g_src[i].previous.sha256, sha) == 0)
            hit = &g_src[i];
    for (int i = 0; i < g_nsrc && !hit; i++)
        if (strcmp(g_src[i].id, out->id) == 0)
            hit = &g_src[i];
    if (hit) {
        str_copy(out->id, sizeof(out->id), hit->id);
        str_copy(out->name, sizeof(out->name), hit->name);
        family_of(hit, out->family, sizeof(out->family));
        const pl_version *v = strcmp(hit->current.sha256, sha) == 0 ? &hit->current : strcmp(hit->previous.sha256, sha) == 0 ? &hit->previous : NULL;
        str_copy(out->version, sizeof(out->version), v ? v->version : "");
    } else {
        str_copy(out->family, sizeof(out->family), family ? family : out->id);
    }
    pthread_mutex_unlock(&g_lock);
}

static void kload_mark(const char *family)
{
    pthread_mutex_lock(&g_kload_lock);
    kload_load_locked();
    int seen = 0;
    for (int i = 0; i < g_nkload; i++)
        seen |= strcmp(g_kload[i], family) == 0;
    if (!seen && g_nkload < KLOAD_MAX)
        str_copy(g_kload[g_nkload++], sizeof(g_kload[0]), family);
    int64_t boot = plat_boot_time();
    sbuf b;
    sb_init(&b);
    sb_printf(&b, "{\"boot\":%lld,\"sent\":[", (long long)boot);
    for (int i = 0; i < g_nkload; i++) {
        if (i)
            sb_putc(&b, ',');
        sb_json_str(&b, g_kload[i]);
    }
    sb_puts(&b, "]}");
    char path[PS5T_PATH_MAX];
    kload_path(path, sizeof(path));
    if (boot > 0 && !b.oom && fs_write_atomic(path, b.p, b.len, 0644) != 0)
        log_msg("payloads: kernel load record not saved");
    sb_free(&b);
    pthread_mutex_unlock(&g_kload_lock);
}

static void source_family(const char *id, char *out, size_t cap)
{
    out[0] = 0;
    pl_source s;
    if (get_source(id, &s) != 0)
        return;
    family_of(&s, out, cap);
}

typedef struct {
    char id[32];
    char *path;
    int force;
} load_arg;

static void load_arg_free(void *p)
{
    load_arg *a = p;
    if (a)
        free(a->path);
    free(a);
}

static int send_guarded(const char *path, const char *family, int force, job *j, char *err, size_t cap)
{
    if (family && !force && kload_seen(family)) {
        str_copy(err, cap, "error.already_loaded_this_boot");
        return -1;
    }
    if (family)
        guard_loading(path, "manual");
    if (send_elf(path, j, err, cap) != 0) {
        if (family)
            guard_load_failed(path);
        return -1;
    }
    if (family)
        kload_mark(family);
    return 0;
}

static void launch_id(const char *id_or_file, char id[32])
{
    size_t n = 0;
    const char *b = strrchr(id_or_file, '/');
    b = b ? b + 1 : id_or_file;
    const char *dot = strrchr(b, '.');
    size_t len = dot && dot != b ? (size_t)(dot - b) : strlen(b);
    for (size_t i = 0; i < len && n + 1 < 32; i++) {
        char c = b[i];
        id[n++] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_') ? c : '-';
    }
    id[n] = 0;
}

static void note_launch(const char *id_or_file)
{
    char id[32];
    launch_id(id_or_file, id);
    if (!id[0])
        return;
    framegen_mods_started(id);
    services_launched();
}

int payloads_info(const char *id, payload_info *out)
{
    pl_source s;
    char path[PS5T_PATH_MAX];
    memset(out, 0, sizeof(*out));
    if (get_source(id, &s) != 0)
        return -1;
    str_copy(out->id, sizeof(out->id), s.id);
    str_copy(out->name, sizeof(out->name), s.name);
    str_copy(out->group, sizeof(out->group), s.group);
    str_copy(out->version, sizeof(out->version), s.current.version);
    str_copy(out->sha, sizeof(out->sha), s.current.sha256);
    out->installed = payloads_file(id, path, sizeof(path)) == 0;
    out->active = s.active;
    int pids[4];
    out->running = s.nprocs > 0 && source_pids(&s, pids, 4) > 0;
    return 0;
}

int payloads_group(const char *group, char (*ids)[32], int max)
{
    int n = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_nsrc && n < max; i++)
        if (strcmp(g_src[i].group, group) == 0)
            str_copy(ids[n++], sizeof(ids[0]), g_src[i].id);
    pthread_mutex_unlock(&g_lock);
    return n;
}

int payloads_installed(const char *id, char *version, size_t cap)
{
    char path[PS5T_PATH_MAX];
    pl_source s;
    version[0] = 0;
    if (payloads_file(id, path, sizeof(path)) != 0 || get_source(id, &s) != 0)
        return 0;
    str_copy(version, cap, s.current.version);
    return 1;
}

int payloads_ensure(job *j, const char *id, const char *version, char *err, size_t cap)
{
    char have[64];
    pl_source s;
    if (payloads_installed(id, have, sizeof(have)) && (get_source(id, &s) != 0 || strcmp(s.current.sha256, NOTF_OLD_SHA) != 0))
        return 0;
    sbuf res;
    sb_init(&res);
    int rc = do_update(j, id, version, 0, &res, err, cap);
    sb_free(&res);
    return rc;
}

int payloads_start(job *j, const char *id, int force, char *err, size_t cap)
{
    char path[PS5T_PATH_MAX];
    if (payloads_file(id, path, sizeof(path)) != 0) {
        str_copy(err, cap, "error.not_installed");
        return -1;
    }
    if (framegen_mods_gate(id, err, cap) != 0)
        return -1;
    char fam[32];
    source_family(id, fam, sizeof(fam));
    job_progress(j, 50, "job.sending", id);
    if (send_guarded(path, fam[0] ? fam : NULL, force, j, err, cap) != 0)
        return -1;
    note_launch(id);
    i18n_arg args[] = {{"name", id}};
    i18n_notify(NOTE_PAYLOADS, "notify.payload_sent", args, 1);
    return 0;
}

static int load_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    (void)res;
    const load_arg *a = arg;
    return payloads_start(j, a->id, a->force, err, cap);
}

static int send_path_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    (void)res;
    const load_arg *a = arg;
    const char *path = a->path;
    const char *b = strrchr(path, '/');
    const char *name = b ? b + 1 : path;
    job_progress(j, 50, "job.sending", name);
    if (send_guarded(path, kernel_family(name), a->force, j, err, cap) != 0)
        return -1;
    note_launch(name);
    i18n_arg args[] = {{"name", name}};
    i18n_notify(NOTE_PAYLOADS, "notify.payload_sent", args, 1);
    return 0;
}

int payloads_send_path_submit(const char *real_path)
{
    return payloads_send_path_submit_ex(real_path, 0);
}

int payloads_send_path_submit_ex(const char *real_path, int force)
{
    if (!fs_is_file(real_path))
        return -2;
    load_arg *a = calloc(1, sizeof(*a));
    if (!a)
        return -1;
    a->path = strdup(real_path);
    a->force = force != 0;
    if (!a->path) {
        free(a);
        return -1;
    }
    char key[PS5T_PATH_MAX + 8];
    int keyed = strlen(a->path) < 250;
    if (keyed)
        snprintf(key, sizeof(key), "%s/%d", a->path, a->force);
    return jobs_submit_key("payloads.send", keyed ? key : NULL, LANE_LOCAL, send_path_job, a, load_arg_free);
}

static char *dup_id(const char *id)
{
    if (!valid_id(id))
        return NULL;
    return strdup(id);
}

int payloads_check_submit(void)
{
    return jobs_submit("payloads.check", LANE_LOCAL, check_job, NULL, NULL);
}

int payloads_add_submit(const char *link, const char *file)
{
    add_arg *a = calloc(1, sizeof(*a));
    if (!a)
        return -1;
    if (!link || !link[0] || strlen(link) >= sizeof(a->link) || (file && strlen(file) >= sizeof(a->file))) {
        free(a);
        return -2;
    }
    str_copy(a->link, sizeof(a->link), link);
    str_copy(a->file, sizeof(a->file), file ? file : "");
    return jobs_submit("payloads.add", LANE_LOCAL, add_job, a, free);
}

int payloads_update_submit(const char *id, const char *version)
{
    if (!valid_id(id) || (version && strlen(version) >= sizeof(((update_arg *)0)->version)))
        return -2;
    update_arg *a = calloc(1, sizeof(*a));
    if (!a)
        return -1;
    str_copy(a->id, sizeof(a->id), id);
    str_copy(a->version, sizeof(a->version), version ? version : "");
    char key[160];
    snprintf(key, sizeof(key), "%s/%s", a->id, a->version);
    return jobs_submit_key("payloads.update", key, LANE_LOCAL, update_job, a, free);
}

int payloads_versions_submit(const char *id)
{
    char *a = dup_id(id);
    return a ? jobs_submit_key("payloads.versions", a, LANE_CLOUD, versions_job, a, free) : -2;
}

int payloads_auto_submit(void)
{
    return jobs_submit("payloads.auto", LANE_LOCAL, auto_job, NULL, NULL);
}

int payloads_reset_sources(void)
{
    pthread_mutex_lock(&g_lock);
    defaults_locked();
    for (int i = 0; i < g_nsrc; i++)
        load_meta_locked(&g_src[i]);
    int rc = save_sources_locked();
    pthread_mutex_unlock(&g_lock);
    return rc;
}

static int apply_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    const load_arg *a = arg;
    pl_source s;
    char file[PS5T_PATH_MAX];
    if (get_source(a->id, &s) != 0 || payloads_file(a->id, file, sizeof(file)) != 0) {
        str_copy(err, cap, "error.not_installed");
        return -1;
    }
    if (!a->force && autoload_held(a->id) && guard_boot_check(file, err, cap) != 0)
        return -1;
    job_progress(j, 50, "job.installing", s.name);
    char placed_at[PS5T_PATH_MAX], pending[PS5T_PATH_MAX];
    int rc = place_on_console(&s, file, 1, placed_at, sizeof(placed_at), pending, sizeof(pending));
    if (rc < 0) {
        str_copy(err, cap, "error.io");
        return -1;
    }
    if (rc > 0)
        mark_restart(s.id);
    sb_puts(res, "{\"console_copy\":");
    sb_json_str(res, placed_at);
    sb_putc(res, '}');
    return 0;
}

int payloads_apply_submit(const char *id, int confirmed)
{
    if (!valid_id(id))
        return -2;
    load_arg *a = calloc(1, sizeof(*a));
    if (!a)
        return -1;
    str_copy(a->id, sizeof(a->id), id);
    a->force = confirmed;
    return jobs_submit_key("payloads.apply", a->id, LANE_LOCAL, apply_job, a, free);
}

static int refresh_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    (void)j;
    (void)arg;
    (void)res;
    (void)err;
    (void)cap;
    ps5t_config c;
    config_get(&c);
    if (c.autoload_count)
        autoload_sync(c.autoload[0].id);
    return 0;
}

int autoload_refresh_submit(void)
{
    return jobs_submit("payloads.refresh", LANE_LOCAL, refresh_job, NULL, NULL);
}

int payloads_rollback_submit(const char *id)
{
    char *a = dup_id(id);
    return a ? jobs_submit_key("payloads.rollback", a, LANE_LOCAL, rollback_job, a, free) : -2;
}

int payloads_load_submit(const char *id)
{
    return payloads_load_submit_ex(id, 0);
}

int payloads_load_submit_ex(const char *id, int force)
{
    if (!valid_id(id))
        return -2;
    load_arg *a = calloc(1, sizeof(*a));
    if (!a)
        return -1;
    str_copy(a->id, sizeof(a->id), id);
    a->force = force != 0;
    char key[48];
    snprintf(key, sizeof(key), "%s/%d", a->id, a->force);
    return jobs_submit_key("payloads.load", key, LANE_LOCAL, load_job, a, load_arg_free);
}

static int autoload_has_line(const char *text, const char *name);

static int autoload_held(const char *id)
{
    pl_source s;
    char src[PS5T_PATH_MAX], path[PS5T_PATH_MAX], fname[64], have[65], ver[48];
    if (get_source(id, &s) != 0 || !s.kernel || payloads_file(id, src, sizeof(src)) != 0 || guard_proven(s.current.sha256))
        return 0;
    if (console_target(&s, path, sizeof(path), ver, sizeof(ver)) == 0 && console_sha(path, have) == 0 && strcmp(have, s.current.sha256) != 0)
        return 1;
    autoload_fname(id, fname, sizeof(fname));
    al_list lists[AUTOLOAD_LISTS];
    int nl = autoload_lists(lists, AUTOLOAD_LISTS), held = 0;
    for (int i = 0; i < nl && !held; i++) {
        char *text = NULL;
        size_t len = 0;
        snprintf(path, sizeof(path), "%s/%s", lists[i].dir, fname);
        if (console_sha(path, have) != 0 || strcmp(have, s.current.sha256) == 0)
            continue;
        ps5t_path(path, sizeof(path), "%s/autoload.txt", lists[i].dir);
        held = fs_read_all(path, &text, &len, 65536) == 0 && autoload_has_line(text, fname);
        free(text);
    }
    return held;
}

static int kernel_allowed(const char *id, const char *src)
{
    pl_source s;
    char why[64];
    return get_source(id, &s) != 0 || !s.kernel || guard_boot_check(src, why, sizeof(why)) == 0;
}

static int same_content(const char *a, const char *b)
{
    char x[65], y[65];
    return fs_size(a) == fs_size(b) && sha256_file_hex(a, x) == 0 && sha256_file_hex(b, y) == 0 && strcmp(x, y) == 0;
}

static int build_autoload(sbuf *out, int copy, const char *approved, char *err, size_t cap)
{
    ps5t_config c;
    config_get(&c);
    char dir[PS5T_PATH_MAX];
    ps5t_path(dir, sizeof(dir), AUTOLOAD_DIR);
    if (copy && fs_mkdirs(dir, 0777) != 0) {
        str_copy(err, cap, "error.io");
        return -1;
    }
    if (c.autoload_count == 0) {
        str_copy(err, cap, "error.autoload_empty");
        return -1;
    }
    for (int i = 0; i < c.autoload_count; i++) {
        char src[PS5T_PATH_MAX];
        if (payloads_file(c.autoload[i].id, src, sizeof(src)) != 0) {
            snprintf(err, cap, "error.not_installed");
            sb_reset(out);
            sb_puts(out, c.autoload[i].id);
            return -2;
        }
        char fname[64];
        snprintf(fname, sizeof(fname), "%s%s", c.autoload[i].id, ext_of(src));
        if (copy) {
            char dst[PS5T_PATH_MAX];
            snprintf(dst, sizeof(dst), "%s/%s", dir, fname);
            int allowed = !approved || strcmp(approved, c.autoload[i].id) == 0 || kernel_allowed(c.autoload[i].id, src);
            if (!allowed && !fs_is_file(dst))
                continue;
            if (allowed && strcmp(src, dst) != 0 && !same_content(src, dst) && fs_copy(src, dst, 0644) != 0) {
                str_copy(err, cap, "error.io");
                return -1;
            }
        }
        sb_printf(out, "%s\n", fname);
        if (c.autoload[i].delay_ms > 0)
            sb_printf(out, "!%d\n", c.autoload[i].delay_ms);
    }
    return 0;
}

int autoload_preview(sbuf *out)
{
    char err[64];
    sbuf tmp;
    sb_init(&tmp);
    int rc = build_autoload(&tmp, 0, NULL, err, sizeof(err));
    sb_puts(out, "{\"ok\":");
    sb_puts(out, rc == 0 ? "true" : "false");
    sb_puts(out, ",\"text\":");
    sb_json_str(out, rc == 0 ? tmp.p : "");
    sb_puts(out, ",\"error\":");
    sb_json_str(out, rc == 0 ? "" : err);
    sb_puts(out, ",\"missing\":");
    sb_json_str(out, rc == -2 ? tmp.p : "");
    sb_putc(out, '}');
    sb_free(&tmp);
    return 0;
}

int autoload_is_ours(const char *path)
{
    char managed[PS5T_PATH_MAX];
    config_path(managed, sizeof(managed), "autoload-managed.txt");
    char *old = NULL, *ours = NULL;
    size_t len = 0, ours_len = 0;
    int mine = fs_read_all(path, &old, &len, 65536) == 0 && fs_read_all(managed, &ours, &ours_len, 65536) == 0 &&
               len == ours_len && memcmp(old, ours, len) == 0;
    free(old);
    free(ours);
    return mine;
}

static int autoload_sync(const char *id)
{
    ps5t_config c;
    config_get(&c);
    int listed = 0;
    for (int i = 0; i < c.autoload_count; i++)
        listed |= strcmp(c.autoload[i].id, id) == 0;
    char path[PS5T_PATH_MAX];
    ps5t_path(path, sizeof(path), AUTOLOAD_DIR "/autoload.txt");
    if (!c.autoload_sync || !listed)
        return 0;
    if (!autoload_is_ours(path))
        return 0;
    char managed[PS5T_PATH_MAX];
    config_path(managed, sizeof(managed), "autoload-managed.txt");
    char *old = NULL;
    size_t len = 0;
    if (fs_read_all(path, &old, &len, 65536) != 0)
        return 0;
    char err[64];
    sbuf text;
    sb_init(&text);
    int ok = build_autoload(&text, 1, "", err, sizeof(err)) == 0;
    if (ok && (len != text.len || memcmp(old, text.p, len) != 0))
        ok = fs_write_atomic(path, text.p, text.len, 0644) == 0 &&
             fs_write_atomic(managed, text.p, text.len, 0644) == 0;
    free(old);
    sb_free(&text);
    if (!ok)
        log_msg("autoload: sync after %s update failed", id);
    return ok;
}

static void backup_name(const char *dir, char *out, size_t cap)
{
    char stamp[32];
    struct stat st;
    time_stamp(stamp, sizeof(stamp), now_unix());
    snprintf(out, cap, "%s/autoload.txt.bak-%s", dir, stamp);
    for (int i = 1; i < 100 && lstat(out, &st) == 0; i++)
        snprintf(out, cap, "%s/autoload.txt.bak-%s-%d", dir, stamp, i);
}

static int autoload_kernels_ok(char *err, size_t cap)
{
    ps5t_config c;
    config_get(&c);
    for (int i = 0; i < c.autoload_count; i++) {
        char src[PS5T_PATH_MAX];
        pl_source s;
        if (get_source(c.autoload[i].id, &s) == 0 && s.kernel && payloads_file(s.id, src, sizeof(src)) == 0 &&
            guard_boot_check(src, err, cap) != 0)
            return 0;
    }
    return 1;
}

static int autoload_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    if (!arg && !autoload_kernels_ok(err, cap))
        return -1;
    job_progress(j, 30, "job.writing_autoload", NULL);
    sbuf text;
    sb_init(&text);
    int rc = build_autoload(&text, 1, NULL, err, cap);
    if (rc == -2) {
        sb_puts(res, "{\"missing\":");
        sb_json_str(res, text.p);
        sb_putc(res, '}');
    }
    if (rc != 0) {
        sb_free(&text);
        return -1;
    }
    char dir[PS5T_PATH_MAX], path[PS5T_PATH_MAX];
    ps5t_path(dir, sizeof(dir), AUTOLOAD_DIR);
    snprintf(path, sizeof(path), "%s/autoload.txt", dir);
    if (fs_is_file(path)) {
        char bak[PS5T_PATH_MAX];
        backup_name(dir, bak, sizeof(bak));
        if (fs_copy(path, bak, 0644) != 0) {
            sb_free(&text);
            str_copy(err, cap, "error.io");
            return -1;
        }
    }
    rc = fs_write_atomic(path, text.p, text.len, 0644);
    if (rc == 0) {
        char managed[PS5T_PATH_MAX];
        config_path(managed, sizeof(managed), "autoload-managed.txt");
        fs_write_atomic(managed, text.p, text.len, 0644);
        sb_puts(res, "{\"text\":");
        sb_json_str(res, text.p);
        sb_puts(res, ",\"path\":");
        sb_json_str(res, AUTOLOAD_DIR "/autoload.txt");
        sb_putc(res, '}');
        pthread_mutex_lock(&g_lock);
        g_autoload_written = now_unix();
        pthread_mutex_unlock(&g_lock);
        i18n_notify(NOTE_PAYLOADS, "notify.autoload_written", NULL, 0);
    } else {
        str_copy(err, cap, "error.io");
    }
    sb_free(&text);
    return rc;
}

int autoload_setup_submit(int confirmed)
{
    static int yes;
    return jobs_submit("autoload.setup", LANE_LOCAL, autoload_job, confirmed ? &yes : NULL, NULL);
}

static int autoload_has_line(const char *text, const char *name)
{
    size_t n = strlen(name);
    for (const char *p = text; p && *p;) {
        while (*p == ' ' || *p == '\t')
            p++;
        const char *end = strchr(p, '\n');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        while (len && (p[len - 1] == '\r' || p[len - 1] == ' ' || p[len - 1] == '\t'))
            len--;
        if (len == n && strncmp(p, name, n) == 0)
            return 1;
        p = end ? end + 1 : NULL;
    }
    return 0;
}

static int autoload_list_at(const char *dir, char *out, size_t cap);

static int autoload_lists(al_list *out, int max)
{
    char usb[32];
    int n = 1;
    char path[PS5T_PATH_MAX];
    out[0].entry[0] = 0;
    str_copy(out[0].dir, sizeof(out[0].dir), AUTOLOAD_DIR);
    for (int i = 0; i < 8; i++) {
        snprintf(usb, sizeof(usb), "/mnt/usb%d/ps5_autoloader", i);
        if (autoload_list_at(usb, path, sizeof(path))) {
            str_copy(out[0].dir, sizeof(out[0].dir), usb);
            break;
        }
    }
    for (int b = 0; b <= 8 && n < max; b++) {
        char parent[32];
        if (b < 8)
            snprintf(parent, sizeof(parent), "/mnt/usb%d", b);
        else
            str_copy(parent, sizeof(parent), "/data");
        char real[PS5T_PATH_MAX];
        ps5t_path(real, sizeof(real), "%s", parent);
        DIR *d = opendir(real);
        if (!d)
            continue;
        struct dirent *e;
        while (n < max && (e = readdir(d)) != NULL) {
            if (strncmp(e->d_name, "ps5_autoloader_", 15) != 0 || !e->d_name[15] || strlen(e->d_name + 15) >= sizeof(out[0].entry))
                continue;
            int seen = 0;
            for (int k = 1; k < n && !seen; k++)
                seen = strcmp(out[k].entry, e->d_name + 15) == 0;
            char dir[PS5T_PATH_MAX];
            snprintf(dir, sizeof(dir), "%s/%s", parent, e->d_name);
            if (seen || !autoload_list_at(dir, path, sizeof(path)))
                continue;
            str_copy(out[n].entry, sizeof(out[n].entry), e->d_name + 15);
            str_copy(out[n].dir, sizeof(out[n].dir), dir);
            n++;
        }
        closedir(d);
    }
    return n;
}

static int autoload_add_to(const char *virt_dir, const char *src, const char *fname, int wait_ms, int front, int *added, char *err, size_t cap)
{
    char dir[PS5T_PATH_MAX], path[PS5T_PATH_MAX], dst[PS5T_PATH_MAX];
    ps5t_path(dir, sizeof(dir), "%s", virt_dir);
    *added = 0;
    if (fs_mkdirs(dir, 0777) != 0) {
        str_copy(err, cap, "error.io");
        return -1;
    }
    snprintf(dst, sizeof(dst), "%s/%s", dir, fname);
    if (strcmp(src, dst) != 0 && fs_copy(src, dst, 0644) != 0) {
        str_copy(err, cap, "error.io");
        return -1;
    }
    snprintf(path, sizeof(path), "%s/autoload.txt", dir);
    char *text = NULL;
    size_t len = 0;
    int exists = fs_read_all(path, &text, &len, 65536) == 0;
    if (!exists && fs_is_file(path)) {
        str_copy(err, cap, "error.io");
        return -1;
    }
    int rc = 0;
    if (!(exists && autoload_has_line(text, fname))) {
        sbuf out;
        sb_init(&out);
        if (front)
            sb_printf(&out, "%s\n", fname);
        if (exists && len) {
            if (front && wait_ms > 0)
                sb_printf(&out, "!%d\n", wait_ms);
            sb_puts(&out, text);
            if (text[len - 1] != '\n')
                sb_putc(&out, '\n');
            char bak[PS5T_PATH_MAX];
            backup_name(dir, bak, sizeof(bak));
            if (fs_copy(path, bak, 0644) != 0)
                rc = -1;
            if (!front && wait_ms > 0)
                sb_printf(&out, "!%d\n", wait_ms);
        }
        if (!front)
            sb_printf(&out, "%s\n", fname);
        if (rc == 0)
            rc = fs_write_atomic(path, out.p, out.len, 0644);
        sb_free(&out);
        if (rc != 0)
            str_copy(err, cap, "error.io");
        else
            *added = 1;
    }
    free(text);
    return rc;
}

int autoload_dirs(char (*dirs)[PS5T_PATH_MAX], int max)
{
    al_list *lists = calloc((size_t)max, sizeof(*lists));
    int n = lists ? autoload_lists(lists, max) : 0;
    for (int i = 0; i < n; i++)
        str_copy(dirs[i], sizeof(dirs[i]), lists[i].dir);
    free(lists);
    return n;
}

int autoload_put_front(const char *dir, const char *src, const char *line, char *err, size_t cap)
{
    int added;
    return autoload_add_to(dir, src, line, KERNEL_WAIT_MS, 1, &added, err, cap);
}

static int autoload_self_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    (void)arg;
    char src[PS5T_PATH_MAX];
    if (payloads_file(SELF_ID, src, sizeof(src)) != 0) {
        str_copy(err, cap, "error.not_installed");
        return -1;
    }
    char fname[64];
    snprintf(fname, sizeof(fname), "%s%s", SELF_ID, ext_of(src));
    al_list lists[AUTOLOAD_LISTS];
    int nl = autoload_lists(lists, AUTOLOAD_LISTS);
    char list_path[PS5T_PATH_MAX];
    ps5t_path(list_path, sizeof(list_path), "%s/autoload.txt", lists[0].dir);
    char *list = NULL;
    size_t list_len = 0;
    int list_exists = fs_read_all(list_path, &list, &list_len, 65536) == 0;
    int via_pldmgr = list_exists && autoload_has_line(list, PLDMGR_ELF);
    free(list);
    char pmver[32] = "";
    if (via_pldmgr || (!list_exists && nl == 1))
        via_pldmgr = pldmgr_present(pmver, sizeof(pmver));
    if (via_pldmgr) {
        job_progress(j, 30, "job.writing_autoload", NULL);
        char slot[160];
        int added = 0;
        if (pldmgr_install(src, fname, slot, sizeof(slot), err, cap) != 0 || pldmgr_autoload_add(slot, &added, err, cap) != 0)
            return -1;
        sb_printf(res, "{\"added\":%s,\"via\":\"pldmgr\",\"slot\":", added ? "true" : "false");
        sb_json_str(res, slot);
        sb_puts(res, ",\"version\":");
        sb_json_str(res, pmver);
        sb_putc(res, '}');
        return 0;
    }
    job_progress(j, 30, "job.writing_autoload", NULL);
    int added = 0, entries = 0;
    for (int i = 0; i < nl; i++) {
        int one = 0;
        if (autoload_add_to(lists[i].dir, src, fname, 0, 0, &one, err, cap) != 0)
            return -1;
        if (i == 0)
            added = one;
        else
            entries += one;
    }
    pthread_mutex_lock(&g_lock);
    g_autoload_written = now_unix();
    pthread_mutex_unlock(&g_lock);
    sb_printf(res, "{\"added\":%s,\"via\":\"autoload\",\"entries\":%d,\"path\":", added ? "true" : "false", entries);
    snprintf(list_path, sizeof(list_path), "%s/autoload.txt", lists[0].dir);
    sb_json_str(res, list_path);
    sb_putc(res, '}');
    return 0;
}

static int line_is(const char *p, size_t len, const char *want)
{
    while (len && (*p == ' ' || *p == '\t')) {
        p++;
        len--;
    }
    while (len && (p[len - 1] == '\r' || p[len - 1] == ' ' || p[len - 1] == '\t'))
        len--;
    return len == strlen(want) && strncmp(p, want, len) == 0;
}

int autoload_remove_from(const char *virt_dir, const char *fname, char *err, size_t cap)
{
    char dir[PS5T_PATH_MAX], path[PS5T_PATH_MAX];
    ps5t_path(dir, sizeof(dir), "%s", virt_dir);
    snprintf(path, sizeof(path), "%s/autoload.txt", dir);
    char *text = NULL;
    size_t len = 0;
    if (fs_read_all(path, &text, &len, 65536) != 0)
        return 0;
    if (!autoload_has_line(text, fname)) {
        free(text);
        return 0;
    }
    char wait[16], kwait[16];
    snprintf(wait, sizeof(wait), "!%d", AUTOLOAD_WAIT_MS);
    snprintf(kwait, sizeof(kwait), "!%d", KERNEL_WAIT_MS);
    sbuf out;
    sb_init(&out);
    const char *held = NULL;
    size_t held_len = 0;
    int after = 0;
    for (const char *p = text; p && *p;) {
        const char *end = strchr(p, '\n');
        size_t n = end ? (size_t)(end - p) + 1 : strlen(p);
        size_t body = end ? (size_t)(end - p) : n;
        int was_after = after;
        after = 0;
        if (line_is(p, body, fname)) {
            held = NULL;
            after = 1;
        } else if (!was_after || !line_is(p, body, kwait)) {
            if (held)
                sb_putn(&out, held, held_len);
            held = NULL;
            if (line_is(p, body, wait)) {
                held = p;
                held_len = n;
            } else {
                sb_putn(&out, p, n);
            }
        }
        p = end ? end + 1 : NULL;
    }
    if (held)
        sb_putn(&out, held, held_len);
    char bak[PS5T_PATH_MAX];
    backup_name(dir, bak, sizeof(bak));
    int rc = fs_copy(path, bak, 0644) == 0 && fs_write_atomic(path, out.p ? out.p : "", out.len, 0644) == 0 ? 0 : -1;
    sb_free(&out);
    free(text);
    if (rc != 0)
        str_copy(err, cap, "error.io");
    return rc;
}

static int autoload_swap_in(const char *virt_dir, const char *src, const char *from, const char *to, int *swapped, char *err, size_t cap)
{
    char dir[PS5T_PATH_MAX], path[PS5T_PATH_MAX], dst[PS5T_PATH_MAX];
    ps5t_path(dir, sizeof(dir), "%s", virt_dir);
    snprintf(path, sizeof(path), "%s/autoload.txt", dir);
    *swapped = 0;
    char *text = NULL;
    size_t len = 0;
    if (fs_read_all(path, &text, &len, 65536) != 0)
        return 0;
    if (!autoload_has_line(text, from) || autoload_has_line(text, to)) {
        free(text);
        return 0;
    }
    snprintf(dst, sizeof(dst), "%s/%s", dir, to);
    sbuf out;
    sb_init(&out);
    for (const char *p = text; p && *p;) {
        const char *end = strchr(p, '\n');
        size_t n = end ? (size_t)(end - p) + 1 : strlen(p);
        if (line_is(p, end ? (size_t)(end - p) : n, from))
            sb_printf(&out, "%s\n", to);
        else
            sb_putn(&out, p, n);
        p = end ? end + 1 : NULL;
    }
    char bak[PS5T_PATH_MAX];
    backup_name(dir, bak, sizeof(bak));
    int rc = (strcmp(src, dst) == 0 || fs_copy(src, dst, 0644) == 0) && fs_copy(path, bak, 0644) == 0 &&
                     fs_write_atomic(path, out.p, out.len, 0644) == 0
                 ? 0
                 : -1;
    sb_free(&out);
    free(text);
    if (rc != 0)
        str_copy(err, cap, "error.io");
    else
        *swapped = 1;
    return rc;
}

static int same_group(const char *a, const char *b)
{
    pl_source x, y;
    return strcmp(a, b) != 0 && get_source(a, &x) == 0 && get_source(b, &y) == 0 && x.group[0] && strcmp(x.group, y.group) == 0;
}

void autoload_fname(const char *id, char *out, size_t cap)
{
    char src[PS5T_PATH_MAX];
    snprintf(out, cap, "%s%s", id, payloads_file(id, src, sizeof(src)) == 0 ? ext_of(src) : ".elf");
}

typedef struct {
    char id[32];
    int on;
    int confirmed;
} toggle_arg;

int autoload_save_list(const autoload_item *items, int n, char *err, size_t cap)
{
    sbuf js;
    sb_init(&js);
    sb_puts(&js, "{\"autoload\":[");
    for (int i = 0; i < n; i++) {
        if (i)
            sb_putc(&js, ',');
        sb_puts(&js, "{\"id\":");
        sb_json_str(&js, items[i].id);
        sb_printf(&js, ",\"delay_ms\":%d}", items[i].delay_ms);
    }
    sb_puts(&js, "]}");
    jval *v = js.p ? json_parse(js.p, js.len) : NULL;
    sb_free(&js);
    if (!v) {
        str_copy(err, cap, "error.io");
        return -1;
    }
    int rc = config_apply_json(v, err, cap);
    json_free(v);
    return rc;
}

static int autoload_rebuild(const char *approved)
{
    char path[PS5T_PATH_MAX], berr[64];
    ps5t_path(path, sizeof(path), AUTOLOAD_DIR "/autoload.txt");
    sbuf text;
    sb_init(&text);
    int ok = build_autoload(&text, 1, approved, berr, sizeof(berr)) == 0 && fs_write_atomic(path, text.p, text.len, 0644) == 0;
    if (ok) {
        char managed[PS5T_PATH_MAX];
        config_path(managed, sizeof(managed), "autoload-managed.txt");
        ok = fs_write_atomic(managed, text.p, text.len, 0644) == 0;
    }
    sb_free(&text);
    return ok;
}

static int autoload_toggle_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    toggle_arg *a = arg;
    job_progress(j, 20, "job.writing_autoload", NULL);
    char src[PS5T_PATH_MAX], fname[64];
    int have = payloads_file(a->id, src, sizeof(src)) == 0;
    if (a->on && !have) {
        str_copy(err, cap, "error.not_installed");
        return -1;
    }
    snprintf(fname, sizeof(fname), "%s%s", a->id, have ? ext_of(src) : ".elf");
    pl_source me;
    int kernel = get_source(a->id, &me) == 0 && me.kernel;
    if (a->on && kernel && !a->confirmed && guard_boot_check(src, err, cap) != 0)
        return -1;
    ps5t_config c;
    config_get(&c);
    autoload_item items[AUTOLOAD_MAX];
    char peers[MAX_SOURCES][64];
    int n = 0, found = 0, npeers = 0, removed = 0;
    for (int i = 0; i < c.autoload_count; i++) {
        int mine = strcmp(c.autoload[i].id, a->id) == 0;
        int peer = !mine && same_group(c.autoload[i].id, a->id);
        if (mine || peer) {
            removed |= !a->on;
            if (!a->on || found)
                continue;
            found = 1;
            items[n] = c.autoload[i];
            str_copy(items[n].id, sizeof(items[n].id), a->id);
            n++;
            continue;
        }
        char file[PS5T_PATH_MAX];
        if (payloads_file(c.autoload[i].id, file, sizeof(file)) == 0)
            items[n++] = c.autoload[i];
    }
    if (a->on && !found) {
        if (n >= AUTOLOAD_MAX) {
            str_copy(err, cap, "error.bad_request");
            return -1;
        }
        if (kernel) {
            int at = 0;
            pl_source ks;
            while (at < n && get_source(items[at].id, &ks) == 0 && ks.kernel)
                at++;
            memmove(&items[at + 1], &items[at], (size_t)(n - at) * sizeof(items[0]));
            str_copy(items[at].id, sizeof(items[at].id), a->id);
            items[at].delay_ms = at < n ? KERNEL_WAIT_MS : 0;
        } else {
            if (n > 0 && items[n - 1].delay_ms < AUTOLOAD_WAIT_MS)
                items[n - 1].delay_ms = AUTOLOAD_WAIT_MS;
            str_copy(items[n].id, sizeof(items[n].id), a->id);
            items[n].delay_ms = 0;
        }
        n++;
    }
    char ids[MAX_SOURCES][32];
    int nids = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_nsrc && nids < MAX_SOURCES; i++)
        str_copy(ids[nids++], sizeof(ids[0]), g_src[i].id);
    pthread_mutex_unlock(&g_lock);
    for (int i = 0; i < nids; i++)
        if (same_group(ids[i], a->id))
            autoload_fname(ids[i], peers[npeers++], sizeof(peers[0]));
    if (removed && n > 0 && items[n - 1].delay_ms == AUTOLOAD_WAIT_MS)
        items[n - 1].delay_ms = 0;
    if (autoload_save_list(items, n, err, cap) != 0)
        return -1;
    al_list lists[AUTOLOAD_LISTS];
    int nl = autoload_lists(lists, AUTOLOAD_LISTS);
    char pm_list[PS5T_PATH_MAX], pmver[32];
    ps5t_path(pm_list, sizeof(pm_list), "%s/autoload.txt", lists[0].dir);
    char *pm_text = NULL;
    size_t pm_len = 0;
    int pm_mode = fs_read_all(pm_list, &pm_text, &pm_len, 65536) == 0 && autoload_has_line(pm_text, PLDMGR_ELF);
    free(pm_text);
    if (pm_mode && pldmgr_present(pmver, sizeof(pmver))) {
        int changed = 0, one = 0;
        for (int k = 0; k < npeers; k++) {
            if (pldmgr_autoload_drop(peers[k], &one, err, cap) != 0)
                return -1;
            changed |= one;
        }
        char slot[160] = "";
        if (a->on) {
            if (pldmgr_install(src, fname, slot, sizeof(slot), err, cap) != 0 || pldmgr_autoload_put(slot, kernel, &one, err, cap) != 0)
                return -1;
            if (kernel)
                guard_pldmgr_note(fname, src);
        } else if (pldmgr_autoload_drop(fname, &one, err, cap) != 0) {
            return -1;
        }
        changed |= one;
        sb_puts(res, "{\"applied\":true,\"via\":\"pldmgr\",\"changed\":");
        sb_puts(res, changed ? "true" : "false");
        sb_puts(res, ",\"version\":");
        sb_json_str(res, pmver);
        sb_putc(res, '}');
        return 0;
    }
    char path[PS5T_PATH_MAX];
    ps5t_path(path, sizeof(path), AUTOLOAD_DIR "/autoload.txt");
    int ours = n > 0 && strcmp(lists[0].dir, AUTOLOAD_DIR) == 0 && (!fs_is_file(path) || autoload_is_ours(path));
    for (int i = 0; i < nl; i++) {
        if (i == 0 && ours) {
            if (!autoload_rebuild(a->on ? a->id : "")) {
                str_copy(err, cap, "error.io");
                return -1;
            }
            continue;
        }
        int one = 0;
        for (int k = 0; a->on && !one && k < npeers; k++)
            if (autoload_swap_in(lists[i].dir, src, peers[k], fname, &one, err, cap) != 0)
                return -1;
        for (int k = 0; !a->on && k < npeers; k++)
            if (bootlist_drop(lists[i].dir, peers[k], err, cap) != 0)
                return -1;
        if (!one && (a->on ? autoload_add_to(lists[i].dir, src, fname, kernel ? KERNEL_WAIT_MS : AUTOLOAD_WAIT_MS, kernel, &one, err, cap) != 0
                           : bootlist_drop(lists[i].dir, fname, err, cap) != 0))
            return -1;
    }
    pthread_mutex_lock(&g_lock);
    g_autoload_written = now_unix();
    pthread_mutex_unlock(&g_lock);
    char shown[PS5T_PATH_MAX];
    snprintf(shown, sizeof(shown), "%s/autoload.txt", lists[0].dir);
    sb_puts(res, "{\"applied\":true,\"path\":");
    sb_json_str(res, shown);
    sb_putc(res, '}');
    return 0;
}

int autoload_set(job *j, const char *id, int on, char *err, size_t cap)
{
    toggle_arg a = {.on = on, .confirmed = 1};
    sbuf res;
    str_copy(a.id, sizeof(a.id), id);
    sb_init(&res);
    int rc = autoload_toggle_job(j, &a, &res, err, cap);
    sb_free(&res);
    return rc;
}

int autoload_toggle_submit(const char *id, int on, int confirmed)
{
    pl_source s;
    if (!valid_id(id) || (on && (get_source(id, &s) != 0 || strcmp(s.kind, "files") == 0)))
        return -2;
    toggle_arg *a = calloc(1, sizeof(*a));
    if (!a)
        return -1;
    str_copy(a->id, sizeof(a->id), id);
    a->on = on != 0;
    a->confirmed = confirmed != 0;
    return jobs_submit("boot.autoload", LANE_LOCAL, autoload_toggle_job, a, free);
}

static int boot_running(const plat_proc *procs, int n, const char *base)
{
    for (int i = 0; i < n; i++)
        if (strncmp(procs[i].name, base, PLAT_PROC_NAME - 1) == 0)
            return 1;
    return 0;
}

static void job_sleep(job *j, int ms)
{
    int64_t end = now_mono_ms() + ms;
    for (int64_t left = ms; left > 0 && !job_cancelled(j); left = end - now_mono_ms())
        sleep_ms(left < 200 ? (unsigned)left : 200);
}

static int boot_autoload_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    (void)arg;
    al_list lists[1];
    char list[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    autoload_lists(lists, 1);
    if (!autoload_list_at(lists[0].dir, list, sizeof(list))) {
        sb_puts(res, "{\"launched\":0,\"skipped\":0,\"missing\":0,\"list\":null}");
        return 0;
    }
    ps5t_path(real, sizeof(real), "%s", list);
    char *text = NULL;
    size_t len = 0;
    if (fs_read_all(real, &text, &len, 65536) != 0) {
        str_copy(err, cap, "error.io");
        return -1;
    }
    for (int i = 0; i < 40 && !payloads_elfldr_up() && !job_cancelled(j); i++)
        sleep_ms(250);
    char self_sha[65] = "";
    sha256_file_hex(plat_self_elf(), self_sha);
    plat_proc *procs = NULL;
    int nproc = proc_snapshot(&procs);
    if (nproc < 0)
        nproc = 0;
    int launched = 0, skipped = 0, missing = 0;
    char *save = NULL;
    for (char *line = strtok_r(text, "\n", &save); line && !job_cancelled(j); line = strtok_r(NULL, "\n", &save)) {
        char *hash = strchr(line, '#');
        if (hash)
            *hash = 0;
        size_t l = strlen(line);
        while (l && isspace((unsigned char)line[l - 1]))
            line[--l] = 0;
        while (*line && isspace((unsigned char)*line))
            line++;
        if (!*line || *line == '@')
            continue;
        if (*line == '!') {
            int ms = atoi(line + 1);
            if (ms > 0 && ms <= 600000)
                job_sleep(j, ms);
            continue;
        }
        char virt[PS5T_PATH_MAX], file[PS5T_PATH_MAX];
        if (*line == '/')
            str_copy(virt, sizeof(virt), line);
        else
            snprintf(virt, sizeof(virt), "%s/%s", lists[0].dir, line);
        ps5t_path(file, sizeof(file), "%s", virt);
        const char *base = strrchr(virt, '/');
        base = base ? base + 1 : virt;
        if (!fs_is_file(file)) {
            log_msg("autoload: %s not found", virt);
            missing++;
            continue;
        }
        char sha[65] = "";
        char self_name[64];
        snprintf(self_name, sizeof(self_name), "%s.elf", SELF_ID);
        if (strcasecmp(base, self_name) == 0 || (self_sha[0] && sha256_file_hex(file, sha) == 0 && strcmp(sha, self_sha) == 0) ||
            boot_running(procs, nproc, base)) {
            skipped++;
            continue;
        }
        const char *family = kernel_family(base);
        if (family && kload_seen(family)) {
            skipped++;
            continue;
        }
        char e[64] = "", id[32];
        launch_id(base, id);
        if (framegen_mods_gate(id, e, sizeof(e)) != 0) {
            log_msg("autoload: %s skipped (%s)", virt, e);
            skipped++;
            continue;
        }
        if (family)
            guard_loading(file, "autoload");
        if (payloads_run_file(file, j, e, sizeof(e)) != 0) {
            if (family)
                guard_load_failed(file);
            log_msg("autoload: %s failed (%s)", virt, e);
            missing++;
            continue;
        }
        if (family)
            kload_mark(family);
        note_launch(base);
        log_msg("autoload: started %s", virt);
        launched++;
        sleep_ms(500);
    }
    free(procs);
    free(text);
    if (job_cancelled(j)) {
        str_copy(err, cap, "error.cancelled");
        return -1;
    }
    sb_printf(res, "{\"launched\":%d,\"skipped\":%d,\"missing\":%d,\"list\":", launched, skipped, missing);
    sb_json_str(res, list);
    sb_puts(res, "}");
    return 0;
}

int payloads_boot_autoload_submit(void)
{
    return jobs_submit_key("payloads.boot_autoload", "boot", LANE_LOCAL, boot_autoload_job, NULL, NULL);
}

int autoload_self_submit(void)
{
    return jobs_submit("autoload.self", LANE_LOCAL, autoload_self_job, NULL, NULL);
}

static int autoload_list_at(const char *dir, char *out, size_t cap)
{
    char probe[PS5T_PATH_MAX];
    snprintf(out, cap, "%s/autoload.txt", dir);
    ps5t_path(probe, sizeof(probe), "%s", out);
    return fs_is_file(probe);
}

static int autoload_override(char *out, size_t cap)
{
    char usb[32];
    for (int i = 0; i < 8; i++) {
        snprintf(usb, sizeof(usb), "/mnt/usb%d/ps5_autoloader", i);
        if (autoload_list_at(usb, out, cap))
            return 1;
    }
    out[0] = 0;
    return 0;
}

void autoload_status_json(sbuf *b)
{
    char path[PS5T_PATH_MAX];
    ps5t_path(path, sizeof(path), AUTOLOAD_DIR "/autoload.txt");
    char *text = NULL;
    size_t len = 0;
    int exists = fs_read_all(path, &text, &len, 65536) == 0;
    sb_printf(b, "{\"exists\":%s,\"path\":", exists ? "true" : "false");
    sb_json_str(b, AUTOLOAD_DIR "/autoload.txt");
    sb_puts(b, ",\"text\":");
    sb_json_str(b, exists ? text : "");
    sb_puts(b, ",\"override\":");
    char over[PS5T_PATH_MAX];
    sb_json_str(b, autoload_override(over, sizeof(over)) ? over : "");
    al_list lists[AUTOLOAD_LISTS];
    int nl = autoload_lists(lists, AUTOLOAD_LISTS);
    sb_puts(b, ",\"entries\":[");
    for (int i = 1; i < nl; i++) {
        sb_puts(b, i > 1 ? ",{\"entry\":" : "{\"entry\":");
        sb_json_str(b, lists[i].entry);
        sb_puts(b, ",\"path\":");
        char lp[PS5T_PATH_MAX];
        snprintf(lp, sizeof(lp), "%s/autoload.txt", lists[i].dir);
        sb_json_str(b, lp);
        sb_putc(b, '}');
    }
    sb_putc(b, ']');
    pthread_mutex_lock(&g_lock);
    sb_printf(b, ",\"written\":%lld}", (long long)g_autoload_written);
    pthread_mutex_unlock(&g_lock);
    free(text);
}

static int source_pids(const pl_source *s, int *pids, int max)
{
    plat_proc *procs = NULL;
    int nproc = proc_snapshot(&procs);
    if (nproc < 0)
        return -1;
    int n = 0;
    for (int i = 0; i < nproc && n < max; i++)
        if (proc_matches(s, procs[i].name))
            pids[n++] = procs[i].pid;
    free(procs);
    return n;
}

static int pid_alive(const int *now, int nnow, int pid)
{
    for (int i = 0; i < nnow; i++)
        if (now[i] == pid)
            return 1;
    return 0;
}

static int wait_gone(const pl_source *s, const int *pids, int n, int polls)
{
    int now[64];
    for (int p = 0; p < polls; p++) {
        sleep_ms(STOP_POLL_MS);
        int nn = source_pids(s, now, 64);
        if (nn < 0)
            continue;
        int alive = 0;
        for (int i = 0; i < n; i++)
            alive += pid_alive(now, nn, pids[i]);
        if (!alive)
            return 0;
    }
    return 1;
}

static int quit_kraken(const pl_source *s, const int *pids, int n, char *err, size_t cap)
{
    int status = services_post(KRAKEN_PORT, "/api/quit", "shutdown");
    if (status == 200 && !wait_gone(s, pids, n, QUIT_POLLS))
        return 0;
    log_msg("payloads: %s did not quit (%d)", s->name, status);
    str_copy(err, cap, status == 409 ? "error.mounter_busy" : "error.stop_failed");
    return -1;
}

static int stop_source(const pl_source *s, job *j, int *stopped, int *killed_out, char *err, size_t cap)
{
    int pids[64];
    int n = source_pids(s, pids, 64);
    if (n < 0) {
        str_copy(err, cap, "error.process_list");
        return -1;
    }
    if (n == 0) {
        str_copy(err, cap, "error.not_running");
        return -1;
    }
    int self = (int)getpid();
    for (int i = 0; i < n; i++)
        if (pids[i] <= 1 || pids[i] == self) {
            str_copy(err, cap, "error.stop_refused");
            return -1;
        }
    job_progress(j, 30, "job.stopping", s->name);
    if (strcmp(s->id, KRAKEN_ID) == 0) {
        *stopped = n;
        *killed_out = 0;
        return quit_kraken(s, pids, n, err, cap);
    }
    for (int i = 0; i < n; i++)
        if (plat_proc_signal(pids[i], SIGTERM) != 0)
            log_msg("payloads: SIGTERM to %d failed", pids[i]);
    int killed = 0;
    if (wait_gone(s, pids, n, STOP_POLLS)) {
        int now[64];
        int nn = source_pids(s, now, 64);
        for (int i = 0; i < n && nn > 0; i++)
            if (pid_alive(now, nn, pids[i]) && pids[i] > 1 && pids[i] != self && plat_proc_signal(pids[i], SIGKILL) == 0)
                killed++;
        job_progress(j, 80, "job.stopping", s->name);
        if (wait_gone(s, pids, n, STOP_POLLS)) {
            str_copy(err, cap, "error.stop_failed");
            return -1;
        }
    }
    *stopped = n;
    *killed_out = killed;
    return 0;
}

static int reload_live(const pl_source *s, job *j)
{
    if (s->kernel) {
        char fam[32];
        family_of(s, fam, sizeof(fam));
        return !autoload_held(s->id) && ((fam[0] && kload_seen(fam)) || autoload_listed(s->id)) ? -1 : 0;
    }
    if (!is_role(s, "daemon") || s->nprocs == 0)
        return autoload_listed(s->id) ? -1 : 0;
    int pids[64];
    int n = source_pids(s, pids, 64);
    if (n == 0)
        return 0;
    char file[PS5T_PATH_MAX], e[64] = "";
    if (framegen_mods_gate(s->id, e, sizeof(e)) != 0)
        return 0;
    if (n < 0 || !stoppable(s))
        return -1;
    int stopped = 0, killed = 0;
    if (payloads_file(s->id, file, sizeof(file)) != 0 || stop_source(s, j, &stopped, &killed, e, sizeof(e)) != 0 ||
        payloads_run_file(file, j, e, sizeof(e)) != 0) {
        log_msg("payloads: %s could not be restarted (%s)", s->id, e[0] ? e : "error.io");
        return -1;
    }
    note_launch(s->id);
    log_msg("payloads: %s restarted with the update", s->id);
    return 1;
}

static int stop_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    const char *id = arg;
    pl_source s;
    if (get_source(id, &s) != 0) {
        str_copy(err, cap, "error.not_found");
        return -1;
    }
    if (strcmp(s.id, SELF_ID) == 0) {
        str_copy(err, cap, "error.stop_self");
        return -1;
    }
    if (!is_role(&s, "daemon") || s.kernel || s.nprocs == 0) {
        str_copy(err, cap, "error.stop_not_daemon");
        return -1;
    }
    if (!stoppable(&s)) {
        str_copy(err, cap, "error.stop_refused");
        return -1;
    }
    int n = 0, killed = 0;
    if (stop_source(&s, j, &n, &killed, err, cap) != 0)
        return -1;
    sb_printf(res, "{\"stopped\":%d,\"killed\":%d}", n, killed);
    i18n_arg args[] = {{"name", s.name}};
    i18n_notify(NOTE_PAYLOADS, "notify.payload_stopped", args, 1);
    return 0;
}

int payloads_quit(job *j, const char *id, char *err, size_t cap)
{
    pl_source s;
    int n = 0, killed = 0;
    if (get_source(id, &s) != 0) {
        str_copy(err, cap, "error.stop_failed");
        return -1;
    }
    return stop_source(&s, j, &n, &killed, err, cap);
}

int payloads_stop_submit(const char *id)
{
    char *a = dup_id(id);
    return a ? jobs_submit_key("payloads.stop", a, LANE_LOCAL, stop_job, a, free) : -2;
}

typedef struct {
    char key[CONFIG_KEY_MAX + 1];
    int value;
    size_t voff;
} cfg_entry;

static int no_symlinks(const char *norm)
{
    char part[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    size_t len = strlen(norm);
    if (len >= sizeof(part))
        return -1;
    for (size_t i = 1; i <= len; i++) {
        if (i < len && norm[i] != '/')
            continue;
        memcpy(part, norm, i);
        part[i] = 0;
        ps5t_path(real, sizeof(real), "%s", part);
        struct stat st;
        if (lstat(real, &st) != 0 || S_ISLNK(st.st_mode))
            return -1;
        if (i < len && !S_ISDIR(st.st_mode))
            return -1;
        if (i == len && !S_ISREG(st.st_mode))
            return -1;
    }
    return 0;
}

static int config_open(const pl_source *s, char *real, size_t rcap, char **text, size_t *len, struct stat *st,
                       char *err, size_t cap)
{
    char norm[PS5T_PATH_MAX];
    if (!s->config[0]) {
        str_copy(err, cap, "error.no_config");
        return -1;
    }
    if (config_policy(s->config, norm, sizeof(norm)) != 0 || no_symlinks(norm) != 0) {
        str_copy(err, cap, "error.config_not_allowed");
        return -1;
    }
    ps5t_path(real, rcap, "%s", norm);
    int fd = fs_open_regular(real, O_RDONLY | O_NOFOLLOW, 0);
    if (fd < 0 || fstat(fd, st) != 0 || !S_ISREG(st->st_mode) || st->st_size > CONFIG_MAX_BYTES) {
        if (fd >= 0)
            close(fd);
        str_copy(err, cap, "error.config_not_allowed");
        return -1;
    }
    char *buf = malloc((size_t)st->st_size + 1);
    size_t got = 0;
    ssize_t r = 1;
    while (buf && got < (size_t)st->st_size && (r = read(fd, buf + got, (size_t)st->st_size - got)) > 0)
        got += (size_t)r;
    close(fd);
    if (!buf || r < 0 || got != (size_t)st->st_size) {
        free(buf);
        str_copy(err, cap, "error.io");
        return -1;
    }
    buf[got] = 0;
    if (memchr(buf, 0, got)) {
        free(buf);
        str_copy(err, cap, "error.config_invalid");
        return -1;
    }
    *text = buf;
    *len = got;
    return 0;
}

static int config_parse(const char *text, size_t len, cfg_entry *e, int max)
{
    int n = 0;
    size_t pos = 0;
    while (pos < len && n < max) {
        size_t end = pos;
        while (end < len && text[end] != '\n')
            end++;
        size_t a = pos;
        while (a < end && (text[a] == ' ' || text[a] == '\t'))
            a++;
        size_t eq = a;
        while (eq < end && text[eq] != '=')
            eq++;
        if (a < end && text[a] != '#' && text[a] != ';' && text[a] != '[' && eq < end) {
            size_t kend = eq;
            while (kend > a && (text[kend - 1] == ' ' || text[kend - 1] == '\t'))
                kend--;
            size_t v = eq + 1;
            while (v < end && (text[v] == ' ' || text[v] == '\t'))
                v++;
            size_t t = v < end ? v + 1 : v;
            while (t < end && (text[t] == ' ' || text[t] == '\t' || text[t] == '\r'))
                t++;
            int ok = kend > a && kend - a <= CONFIG_KEY_MAX && v < end && (text[v] == '0' || text[v] == '1') && t == end;
            for (size_t k = a; ok && k < kend; k++)
                if ((unsigned char)text[k] < 0x20)
                    ok = 0;
            for (int k = 0; ok && k < n; k++)
                if (strlen(e[k].key) == kend - a && memcmp(e[k].key, text + a, kend - a) == 0)
                    ok = 0;
            if (ok) {
                memcpy(e[n].key, text + a, kend - a);
                e[n].key[kend - a] = 0;
                e[n].value = text[v] - '0';
                e[n].voff = v;
                n++;
            }
        }
        pos = end + 1;
    }
    return n;
}

static void config_entries_json(sbuf *b, const cfg_entry *e, int n)
{
    sb_puts(b, "{\"entries\":[");
    for (int i = 0; i < n; i++) {
        sb_puts(b, i ? ",{\"key\":" : "{\"key\":");
        sb_json_str(b, e[i].key);
        sb_printf(b, ",\"value\":%d,\"order\":%d}", e[i].value, i);
    }
    sb_puts(b, "]}");
}

int payloads_config_json(const char *id, sbuf *b, char *err, size_t cap)
{
    pl_source s;
    if (!valid_id(id) || get_source(id, &s) != 0) {
        str_copy(err, cap, "error.not_found");
        return -1;
    }
    char real[PS5T_PATH_MAX], *text = NULL;
    size_t len = 0;
    struct stat st;
    if (config_open(&s, real, sizeof(real), &text, &len, &st, err, cap) != 0)
        return -1;
    cfg_entry *e = calloc(CONFIG_MAX_KEYS, sizeof(cfg_entry));
    if (!e) {
        free(text);
        str_copy(err, cap, "error.out_of_memory");
        return -1;
    }
    config_entries_json(b, e, config_parse(text, len, e, CONFIG_MAX_KEYS));
    free(e);
    free(text);
    return 0;
}

typedef struct {
    char id[32];
    int n;
    char keys[CONFIG_MAX_KEYS][CONFIG_KEY_MAX + 1];
    int values[CONFIG_MAX_KEYS];
} config_arg;

static int config_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    const config_arg *a = arg;
    pl_source s;
    if (get_source(a->id, &s) != 0) {
        str_copy(err, cap, "error.not_found");
        return -1;
    }
    job_progress(j, 30, "job.saving_settings", s.name);
    char real[PS5T_PATH_MAX], *text = NULL;
    size_t len = 0;
    struct stat st;
    if (config_open(&s, real, sizeof(real), &text, &len, &st, err, cap) != 0)
        return -1;
    cfg_entry *e = calloc(CONFIG_MAX_KEYS, sizeof(cfg_entry));
    if (!e) {
        free(text);
        str_copy(err, cap, "error.out_of_memory");
        return -1;
    }
    int n = config_parse(text, len, e, CONFIG_MAX_KEYS);
    int rc = 0, changed = 0;
    for (int i = 0; i < a->n && rc == 0; i++) {
        int found = -1;
        for (int k = 0; k < n && found < 0; k++)
            if (strcmp(e[k].key, a->keys[i]) == 0)
                found = k;
        if (found < 0) {
            str_copy(err, cap, "error.config_unknown_key");
            rc = -1;
        } else if (e[found].value != a->values[i]) {
            e[found].value = a->values[i];
            text[e[found].voff] = (char)('0' + a->values[i]);
            changed = 1;
        }
    }
    if (rc == 0 && changed) {
        char norm[PS5T_PATH_MAX];
        struct stat now;
        if (config_policy(s.config, norm, sizeof(norm)) != 0 || no_symlinks(norm) != 0 || lstat(real, &now) != 0 ||
            now.st_ino != st.st_ino || now.st_dev != st.st_dev || now.st_size != st.st_size ||
            now.st_mtime != st.st_mtime) {
            str_copy(err, cap, "error.config_changed");
            rc = -1;
        } else if (fs_write_atomic(real, text, len, st.st_mode & 0777) != 0) {
            str_copy(err, cap, "error.io");
            rc = -1;
        }
    }
    if (rc == 0) {
        config_entries_json(res, e, n);
        if (changed)
            log_msg("payloads: %s settings file updated", s.id);
    }
    free(e);
    free(text);
    return rc;
}

int payloads_config_submit(const char *id, const jval *values, char *err, size_t cap)
{
    if (!valid_id(id) || !values || values->t != J_OBJ || json_len(values) <= 0 || json_len(values) > CONFIG_MAX_KEYS) {
        str_copy(err, cap, "error.bad_request");
        return -2;
    }
    config_arg *a = calloc(1, sizeof(*a));
    if (!a) {
        str_copy(err, cap, "error.out_of_memory");
        return -1;
    }
    str_copy(a->id, sizeof(a->id), id);
    for (jval *v = values->child; v; v = v->next) {
        int bad = !v->key || !v->key[0] || strlen(v->key) > CONFIG_KEY_MAX ||
                  !(v->t == J_NUM && (v->n == 0 || v->n == 1));
        if (bad) {
            free(a);
            str_copy(err, cap, "error.config_bad_value");
            return -2;
        }
        str_copy(a->keys[a->n], sizeof(a->keys[0]), v->key);
        a->values[a->n++] = (int)v->n;
    }
    return jobs_submit_key("payloads.config", a->id, LANE_LOCAL, config_job, a, free);
}
