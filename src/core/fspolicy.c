#include "fspolicy.h"
#include "vfs.h"
#include "util.h"

#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __PROSPERO__
#include <sys/mount.h>
#include <sys/param.h>
#endif

static const char *const g_system[] = {
    "/dev", "/preinst", "/preinst2", "/system", "/system_ex", "/system_data", "/system_tmp",
    "/mnt/sandbox", "/mnt/pfs", "/mnt/disc", "/mnt/shadowmnt", "/hostapp",
};

static const char *const g_anchors[] = {"/data", "/user", "/original_user", "/mnt", "/update", "/usr", "/eap_user", "/eap_vsh"};

static const char *const g_user_roots[] = {"/user", "/original_user", "/mnt/ext0/user", "/mnt/ext1/user"};

#define NUSER_ROOTS (sizeof(g_user_roots) / sizeof(g_user_roots[0]))

static int (*g_busy_hook)(const char *title);

static pthread_once_t g_root_once = PTHREAD_ONCE_INIT;
static char g_root_real[PS5T_PATH_MAX];
static int g_root_ok;

static int under(const char *norm, const char *root)
{
    size_t l = strlen(root);
    return strncmp(norm, root, l) == 0 && (norm[l] == 0 || norm[l] == '/');
}

static int child_of(const char *norm, const char *parent)
{
    size_t l = strlen(parent);
    if (strncmp(norm, parent, l) != 0 || norm[l] != '/' || !norm[l + 1])
        return 0;
    return strchr(norm + l + 1, '/') == NULL;
}

static void root_init(void)
{
    const char *root = ps5t_root();
    if (!root[0]) {
        g_root_real[0] = 0;
        g_root_ok = 1;
        return;
    }
    char *r = realpath(root, NULL);
    if (r && strlen(r) < sizeof(g_root_real)) {
        str_copy(g_root_real, sizeof(g_root_real), strcmp(r, "/") == 0 ? "" : r);
        g_root_ok = 1;
    }
    free(r);
}

#ifdef __PROSPERO__
static char *nullfs_lower(char *res)
{
    for (int depth = 0; res && depth < 4; depth++) {
        struct statfs sf;
        if (statfs(res, &sf) != 0 || strcmp(sf.f_fstypename, "nullfs") != 0 || sf.f_mntfromname[0] != '/')
            break;
        size_t ml = strlen(sf.f_mntonname);
        if (strncmp(res, sf.f_mntonname, ml) != 0 || (res[ml] != 0 && res[ml] != '/'))
            break;
        char lower[PS5T_PATH_MAX];
        int w = snprintf(lower, sizeof(lower), "%s%s", sf.f_mntfromname, res + ml);
        if (w < 0 || (size_t)w >= sizeof(lower))
            break;
        char *next = realpath(lower, NULL);
        if (!next || strcmp(next, res) == 0) {
            free(next);
            break;
        }
        free(res);
        res = next;
    }
    return res;
}
#endif

int fsp_within(const char *child, const char *parent)
{
    if (!child || !parent || child[0] != '/' || parent[0] != '/')
        return 1;
    size_t l = strcmp(parent, "/") == 0 ? 0 : strlen(parent);
    if (strncmp(parent, child, l) == 0 && (child[l] == '/' || child[l] == 0))
        return 1;
    char *a = malloc(PS5T_PATH_MAX), *b = malloc(PS5T_PATH_MAX);
    int rc = 1;
    if (a && b && fsp_canonical(child, a, PS5T_PATH_MAX) == 0 && fsp_canonical(parent, b, PS5T_PATH_MAX) == 0) {
        l = strcmp(b, "/") == 0 ? 0 : strlen(b);
        rc = strncmp(b, a, l) == 0 && (a[l] == '/' || a[l] == 0);
    }
    free(a);
    free(b);
    return rc;
}

int fsp_canonical(const char *norm, char *out, size_t cap)
{
    if (!norm || norm[0] != '/')
        return -1;
    pthread_once(&g_root_once, root_init);
    if (!g_root_ok)
        return -1;
    char *real = malloc(PS5T_PATH_MAX);
    char *res = NULL;
    int rc = -1;
    if (!real || vfs_real(norm, real, PS5T_PATH_MAX) != 0)
        goto done;
    size_t len = strlen(real), cut = len;
    for (;;) {
        char save = real[cut];
        real[cut] = 0;
        res = realpath(cut ? real : "/", NULL);
#ifdef __PROSPERO__
        res = nullfs_lower(res);
#endif
        real[cut] = save;
        if (res)
            break;
        if (errno != ENOENT && errno != ENOTDIR)
            goto done;
        while (cut > 0 && real[cut - 1] != '/')
            cut--;
        if (cut == 0)
            goto done;
        cut--;
    }
    size_t rl = strlen(g_root_real);
    if (rl && !(strncmp(res, g_root_real, rl) == 0 && (res[rl] == 0 || res[rl] == '/'))) {
        str_copy(out, cap, norm);
        rc = 0;
        goto done;
    }
    const char *rel = res + rl;
    const char *tail = real + cut;
    int w = snprintf(out, cap, "%s%s", rel[0] ? rel : (tail[0] ? "" : "/"), tail);
    if (w < 0 || (size_t)w >= cap)
        goto done;
    char tmp[PS5T_PATH_MAX];
    if (vfs_normalize("/", out, tmp, sizeof(tmp)) != 0)
        goto done;
    str_copy(out, cap, tmp);
    rc = 0;
done:
    free(res);
    free(real);
    return rc;
}

static int sys_lex(const char *norm)
{
    if (!norm || norm[0] != '/')
        return 1;
    for (size_t i = 0; i < sizeof(g_system) / sizeof(g_system[0]); i++)
        if (under(norm, g_system[i]))
            return 1;
    return 0;
}

static int locked_lex(const char *norm)
{
    if (sys_lex(norm) || strcmp(norm, "/") == 0)
        return 1;
    for (size_t i = 0; i < sizeof(g_anchors) / sizeof(g_anchors[0]); i++)
        if (strcmp(norm, g_anchors[i]) == 0)
            return 1;
    if (child_of(norm, "/mnt"))
        return 1;
    for (size_t i = 0; i < NUSER_ROOTS; i++) {
        char home[48];
        snprintf(home, sizeof(home), "%s/home", g_user_roots[i]);
        if (strcmp(norm, g_user_roots[i]) == 0 || child_of(norm, g_user_roots[i]) || child_of(norm, home))
            return 1;
    }
    return 0;
}

static int app_lex(const char *norm)
{
    for (size_t i = 0; i < NUSER_ROOTS; i++) {
        char a[48], b[48];
        snprintf(a, sizeof(a), "%s/app", g_user_roots[i]);
        snprintf(b, sizeof(b), "%s/patch", g_user_roots[i]);
        if (under(norm, a) || under(norm, b))
            return 1;
    }
    return 0;
}

static int busy_save_lex(const char *norm)
{
    if (!g_busy_hook)
        return 0;
    for (size_t i = 0; i < NUSER_ROOTS; i++) {
        char home[48];
        int n = snprintf(home, sizeof(home), "%s/home/", g_user_roots[i]);
        if (strncmp(norm, home, (size_t)n) != 0)
            continue;
        const char *p = norm + n;
        const char *s1 = strchr(p, '/');
        if (!s1 || strncmp(s1 + 1, "savedata", 8) != 0)
            return 0;
        const char *s2 = strchr(s1 + 1, '/');
        if (!s2)
            return 0;
        char title[16];
        size_t tl = strcspn(s2 + 1, "/");
        if (tl < 9)
            return 0;
        memcpy(title, s2 + 1, 9);
        title[9] = 0;
        return is_title_id(title) && g_busy_hook(title);
    }
    return 0;
}

static int drive_root(const char *norm, char *out, size_t cap)
{
    if (strncmp(norm, "/mnt/", 5) != 0)
        return 0;
    const char *name = norm + 5;
    int ext = strncmp(name, "ext", 3) == 0, usb = strncmp(name, "usb", 3) == 0;
    if (!ext && !usb)
        return 0;
    const char *end = strchr(name, '/');
    size_t l = end ? (size_t)(end - norm) : strlen(norm);
    if (l + 1 > cap)
        return 0;
    memcpy(out, norm, l);
    out[l] = 0;
    return 1;
}

static int mounted_lex(const char *norm)
{
    char root[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    if (!drive_root(norm, root, sizeof(root)))
        return 1;
    if (vfs_real(root, real, sizeof(real)) != 0)
        return 0;
#ifdef __PROSPERO__
    return fs_is_mount_point(real);
#else
    char mark[PS5T_PATH_MAX];
    snprintf(mark, sizeof(mark), "%s/.unmounted", real);
    return fs_is_dir(real) && !fs_is_file(mark);
#endif
}

typedef int (*lex_fn)(const char *norm);

static int any_form(const char *norm, lex_fn f, int fail)
{
    if (!norm || norm[0] != '/')
        return fail;
    if (f(norm))
        return 1;
    char canon[PS5T_PATH_MAX];
    if (fsp_canonical(norm, canon, sizeof(canon)) != 0)
        return fail;
    return strcmp(canon, norm) != 0 && f(canon);
}

static int all_form(const char *norm, lex_fn f)
{
    if (!norm || norm[0] != '/' || !f(norm))
        return 0;
    char canon[PS5T_PATH_MAX];
    if (fsp_canonical(norm, canon, sizeof(canon)) != 0)
        return 0;
    return strcmp(canon, norm) == 0 || f(canon);
}

static int private_lex(const char *norm)
{
    return vfs_is_private(norm);
}

static int covers_private_lex(const char *norm)
{
    return vfs_covers_private(norm);
}

void fsp_set_busy_hook(int (*hook)(const char *title))
{
    g_busy_hook = hook;
}

int fsp_system(const char *norm)
{
    return any_form(norm, sys_lex, 1);
}

int fsp_locked(const char *norm)
{
    return any_form(norm, locked_lex, 1);
}

int fsp_app_data(const char *norm)
{
    return any_form(norm, app_lex, 1);
}

int fsp_drive_mounted(const char *norm)
{
    return all_form(norm, mounted_lex);
}

int fsp_save_busy(const char *norm)
{
    return any_form(norm, busy_save_lex, 1);
}

int fsp_may_write(const char *norm)
{
    return !fsp_system(norm) && !any_form(norm, private_lex, 1) && !fsp_app_data(norm) && fsp_drive_mounted(norm) &&
           !fsp_save_busy(norm);
}

int fsp_may_remove(const char *norm)
{
    return !fsp_locked(norm) && !any_form(norm, covers_private_lex, 1) && !fsp_app_data(norm) &&
           fsp_drive_mounted(norm) && !fsp_save_busy(norm);
}

int fsp_may_modify(const char *norm, int is_dir, unsigned mode)
{
    if (!fsp_may_remove(norm))
        return 0;
    return !is_dir || (mode & 0700) == 0700;
}

uint64_t fsp_space_margin(const char *norm)
{
    static const char *const sys[] = {"/data", "/user", "/system_data", "/original_user"};
    for (size_t i = 0; i < sizeof(sys) / sizeof(sys[0]); i++)
        if (norm && under(norm, sys[i]))
            return 512ull << 20;
    return 16ull << 20;
}

int fsp_descend(const struct stat *st, dev_t root_dev)
{
    return S_ISDIR(st->st_mode) && st->st_dev == root_dev;
}
