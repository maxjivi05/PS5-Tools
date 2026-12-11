#include "fuzz.h"
#include "../../src/core/fspolicy.h"
#include "../../src/core/util.h"
#include "../../src/core/vfs.h"

#define PRIV "/data/ps5-tools/secure"

static int ref_normalize(const char *base, const char *path, char *out, size_t cap)
{
    char all[PS5T_PATH_MAX * 3];
    if (path[0] == '/')
        snprintf(all, sizeof(all), "%s", path);
    else
        snprintf(all, sizeof(all), "%s/%s", base[0] ? base : "/", path);
    if (strlen(all) >= PS5T_PATH_MAX * 2)
        return -1;
    const char *seg[512];
    size_t len[512];
    int n = 0;
    const char *p = all;
    while (*p) {
        while (*p == '/')
            p++;
        if (!*p)
            break;
        const char *s = p;
        while (*p && *p != '/')
            p++;
        size_t l = (size_t)(p - s);
        if (l == 1 && s[0] == '.')
            continue;
        if (l == 2 && s[0] == '.' && s[1] == '.') {
            if (n)
                n--;
            continue;
        }
        for (size_t i = 0; i < l; i++)
            if ((unsigned char)s[i] < 0x20)
                return -1;
        if (n >= 256)
            return -1;
        seg[n] = s;
        len[n++] = l;
    }
    size_t o = 0;
    if (!n) {
        out[0] = '/';
        out[1] = 0;
        return 0;
    }
    for (int i = 0; i < n; i++) {
        if (o + len[i] + 2 > cap)
            return -1;
        out[o++] = '/';
        memcpy(out + o, seg[i], len[i]);
        o += len[i];
    }
    out[o] = 0;
    return 0;
}

static int under(const char *a, const char *root)
{
    size_t l = strlen(root);
    return strncmp(a, root, l) == 0 && (a[l] == 0 || a[l] == '/');
}

static void check_norm(const char *norm)
{
    size_t n = strlen(norm);
    if (norm[0] != '/' || (n > 1 && norm[n - 1] == '/') || strstr(norm, "//") || strstr(norm, "/./") ||
        strstr(norm, "/../") || (n >= 2 && !strcmp(norm + n - 2, "/.")) || (n >= 3 && !strcmp(norm + n - 3, "/..")))
        abort();
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)norm[i] < 0x20)
            abort();
    char again[PS5T_PATH_MAX];
    if (vfs_normalize("/", norm, again, sizeof(again)) != 0 || strcmp(again, norm) != 0)
        abort();
    if (vfs_is_private(norm) != under(norm, PRIV))
        abort();
    char pre[PS5T_PATH_MAX + 2];
    snprintf(pre, sizeof(pre), "%s/", norm);
    int covers = !strcmp(norm, "/") || under(norm, PRIV) || !strncmp(PRIV, pre, strlen(pre));
    if (vfs_covers_private(norm) != covers)
        abort();
    if (vfs_is_private(norm) && (fsp_may_write(norm) || fsp_may_remove(norm)))
        abort();
    if (covers && fsp_may_remove(norm))
        abort();
    if (fsp_system(norm) && fsp_may_write(norm))
        abort();
    if (!strcmp(norm, "/") && (fsp_may_remove(norm) || !fsp_locked(norm)))
        abort();
    char real[PS5T_PATH_MAX * 2];
    if (vfs_real(norm, real, sizeof(real)) == 0) {
        const char *root = ps5t_root();
        size_t rl = strlen(root);
        if (strncmp(real, root, rl) != 0)
            abort();
        if (strcmp(norm, "/") == 0 ? (real[rl] != 0 && strcmp(real, "/") != 0) : strcmp(real + rl, norm) != 0)
            abort();
    }
}

static void fz_one(const uint8_t *d, size_t n)
{
    char buf[PS5T_PATH_MAX * 3];
    size_t l = n < sizeof(buf) - 1 ? n : sizeof(buf) - 1;
    memcpy(buf, d, l);
    buf[l] = 0;
    const char *base = buf;
    const char *path = buf + strlen(buf) + (strlen(buf) < l ? 1 : 0);
    if (path > buf + l)
        path = buf + l;
    char out[PS5T_PATH_MAX], ref[PS5T_PATH_MAX];
    char nbase[PS5T_PATH_MAX];
    if (vfs_normalize("/", base, nbase, sizeof(nbase)) != 0)
        str_copy(nbase, sizeof(nbase), "/");
    else
        check_norm(nbase);
    int a = vfs_normalize(nbase, path, out, sizeof(out));
    int b = ref_normalize(nbase, path, ref, sizeof(ref));
    if (a != b || (a == 0 && strcmp(out, ref) != 0))
        abort();
    if (a == 0)
        check_norm(out);
    char small[16];
    if (vfs_normalize(nbase, path, small, sizeof(small)) == 0 && (a != 0 || strcmp(small, out) != 0))
        abort();
    vfs_covers_private(base);
    vfs_is_private(base);
}

static const char *const dict[] = {"/data/ps5-tools/secure", "/data/ps5-tools", "/data", "..", "/..", "/.", "//",
                                   "secure", "/mnt/usb0", "/system", "/user/home", "\x01", "\x00", "/data/ps5-tools/securex"};

static void fz_seeds(void)
{
    ps5t_set_root("/fuzzroot");
    fz_dict = dict;
    fz_ndict = (int)(sizeof(dict) / sizeof(dict[0]));
    fz_maxlen = 3000;
    fz_add_seed("/data\0../ps5-tools/./secure/x", 29);
    fz_add_seed("/a/b\0../../../data/ps5-tools/secure", 35);
    fz_add_seed("/\0data/ps5-tools", 16);
    fz_add_seed("/data/ps5-tools/secure/../securex\0.", 35);
    fz_add_str("/x/./y//z/..");
}

FUZZ_MAIN("vfs")
