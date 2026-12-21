#include "vfs.h"
#include "util.h"

#include <string.h>
#include <strings.h>

int vfs_normalize(const char *base, const char *path, char *out, size_t cap)
{
    char tmp[PS5T_PATH_MAX * 2];
    if (!path)
        path = "";
    int w = path[0] == '/' ? snprintf(tmp, sizeof(tmp), "%s", path)
                           : snprintf(tmp, sizeof(tmp), "%s/%s", base && base[0] ? base : "/", path);
    if (w < 0 || (size_t)w >= sizeof(tmp))
        return -1;
    char *parts[256];
    int n = 0;
    char *save = NULL;
    for (char *tok = strtok_r(tmp, "/", &save); tok; tok = strtok_r(NULL, "/", &save)) {
        if (strcmp(tok, ".") == 0 || tok[0] == 0)
            continue;
        if (strcmp(tok, "..") == 0) {
            if (n > 0)
                n--;
            continue;
        }
        for (const char *c = tok; *c; c++)
            if ((unsigned char)*c < 0x20)
                return -1;
        if (n >= 256)
            return -1;
        parts[n++] = tok;
    }
    size_t o = 0;
    if (n == 0) {
        if (cap < 2)
            return -1;
        out[0] = '/';
        out[1] = 0;
        return 0;
    }
    for (int i = 0; i < n; i++) {
        size_t l = strlen(parts[i]);
        if (o + l + 2 > cap)
            return -1;
        out[o++] = '/';
        memcpy(out + o, parts[i], l);
        o += l;
    }
    out[o] = 0;
    return 0;
}

int vfs_real(const char *norm, char *out, size_t cap)
{
    if (!norm || norm[0] != '/')
        return -1;
    int n = snprintf(out, cap, "%s%s", ps5t_root(), strcmp(norm, "/") == 0 && ps5t_root()[0] ? "" : norm);
    if (n < 0 || (size_t)n >= cap)
        return -1;
    if (!out[0])
        str_copy(out, cap, "/");
    return 0;
}

int vfs_resolve(const char *base, const char *path, char *norm, size_t ncap, char *real, size_t rcap)
{
    if (vfs_normalize(base, path, norm, ncap) != 0)
        return -1;
    return vfs_real(norm, real, rcap);
}

static const char *const g_private[] = {"/data/ps5-tools/secure", "/user/data/ps5-tools/secure", "/original_user/data/ps5-tools/secure",
                                        "/data/ps5-tools/lossless", "/user/data/ps5-tools/lossless", "/original_user/data/ps5-tools/lossless",
                                        "/data/ps5-fg-ng/lsfg4.ngp", "/user/data/ps5-fg-ng/lsfg4.ngp", "/original_user/data/ps5-fg-ng/lsfg4.ngp"};

int vfs_is_private(const char *norm)
{
    for (size_t i = 0; i < sizeof(g_private) / sizeof(g_private[0]); i++) {
        size_t l = strlen(g_private[i]);
        if (strncasecmp(norm, g_private[i], l) == 0 && (norm[l] == 0 || norm[l] == '/'))
            return 1;
    }
    return 0;
}

int vfs_covers_private(const char *norm)
{
    if (!norm || norm[0] != '/' || strcmp(norm, "/") == 0 || vfs_is_private(norm))
        return 1;
    size_t l = strlen(norm);
    for (size_t i = 0; i < sizeof(g_private) / sizeof(g_private[0]); i++)
        if (strncasecmp(g_private[i], norm, l) == 0 && g_private[i][l] == '/')
            return 1;
    return 0;
}
