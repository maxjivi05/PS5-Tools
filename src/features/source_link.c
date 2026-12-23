#include "source_link.h"
#include "../core/util.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#define DATE_DIGITS 6
#define RAW_HOST "https://raw.githubusercontent.com/"

static const char *const g_arc[] = {".zip", ".7z", ".tar.gz", ".tgz", ".tar.xz", ".txz", ".tar"};

static size_t ends_with(const char *name, const char *ext)
{
    size_t n = strlen(name), k = strlen(ext);
    return n > k && strcasecmp(name + n - k, ext) == 0 ? k : 0;
}

static size_t ext_len(const char *name)
{
    size_t k = ends_with(name, ".elf");
    if (!k)
        k = ends_with(name, ".bin");
    for (size_t i = 0; !k && i < sizeof(g_arc) / sizeof(g_arc[0]); i++)
        k = ends_with(name, g_arc[i]);
    return k;
}

int source_file_rank(const char *name)
{
    if (ends_with(name, ".elf"))
        return 3;
    if (ends_with(name, ".bin"))
        return 2;
    return ext_len(name) ? 1 : 0;
}

static int repo_part_ok(const char *s, size_t n)
{
    if (n == 0 || n > 100 || (n == 1 && s[0] == '.') || (n == 2 && s[0] == '.' && s[1] == '.'))
        return 0;
    for (size_t i = 0; i < n; i++)
        if (!isalnum((unsigned char)s[i]) && s[i] != '-' && s[i] != '_' && s[i] != '.')
            return 0;
    return 1;
}

static void path_decode(char *out, size_t cap, const char *p, size_t n)
{
    char t[768];
    size_t o = 0;
    for (size_t i = 0; i < n && o + 4 < sizeof(t); i++) {
        if (p[i] == '+') {
            memcpy(t + o, "%2B", 3);
            o += 3;
        } else {
            t[o++] = p[i];
        }
    }
    url_decode(out, cap, t, o);
}

static const char *take_part(const char *p, char *out, size_t cap)
{
    size_t n = strcspn(p, "/");
    path_decode(out, cap, p, n);
    return p[n] ? p + n + 1 : p + n;
}

static int parse_direct(const char *text, source_link *out)
{
    if (strncasecmp(text, "https://", 8) != 0 || strlen(text) >= sizeof(out->url))
        return -1;
    char path[512];
    str_copy(path, sizeof(path), text + 8);
    path[strcspn(path, "?#")] = 0;
    const char *slash = strrchr(path, '/');
    char base[256];
    path_decode(base, sizeof(base), slash ? slash + 1 : "", slash ? strlen(slash + 1) : 0);
    if (!source_file_rank(base))
        return -2;
    snprintf(out->url, sizeof(out->url), "https://%s", text + 8);
    out->url[strcspn(out->url, "#")] = 0;
    base[strlen(base) - ext_len(base)] = 0;
    str_copy_utf8(out->name, sizeof(out->name), base);
    return 0;
}

static int parse_repo(const char *p, source_link *out)
{
    size_t on = strcspn(p, "/");
    if (!p[on] || !repo_part_ok(p, on))
        return -1;
    const char *r = p + on + 1;
    size_t rn = strcspn(r, "/");
    const char *rest = r[rn] ? r + rn + 1 : r + rn;
    if (rn > 4 && strncasecmp(r + rn - 4, ".git", 4) == 0)
        rn -= 4;
    if (!repo_part_ok(r, rn) || on + rn + 2 > sizeof(out->repo))
        return -1;
    snprintf(out->repo, sizeof(out->repo), "%.*s/%.*s", (int)on, p, (int)rn, r);
    snprintf(out->name, sizeof(out->name), "%.*s", (int)rn, r);
    if (strncmp(rest, "releases/tag/", 13) == 0) {
        take_part(rest + 13, out->tag, sizeof(out->tag));
    } else if (strncmp(rest, "releases/download/", 18) == 0) {
        rest = take_part(rest + 18, out->tag, sizeof(out->tag));
        take_part(rest, out->file, sizeof(out->file));
    } else if (strncmp(rest, "releases/latest/download/", 25) == 0) {
        take_part(rest + 25, out->file, sizeof(out->file));
    } else if (strncmp(rest, "blob/", 5) == 0 || strncmp(rest, "raw/", 4) == 0) {
        char raw[512];
        source_link direct;
        memset(&direct, 0, sizeof(direct));
        int n = snprintf(raw, sizeof(raw), RAW_HOST "%s/%s", out->repo, strchr(rest, '/') + 1);
        if (n > 0 && (size_t)n < sizeof(raw) && parse_direct(raw, &direct) == 0)
            *out = direct;
    }
    return 0;
}

int source_link_parse(const char *text, source_link *out)
{
    memset(out, 0, sizeof(*out));
    char t[1024];
    while (text && isspace((unsigned char)*text))
        text++;
    if (!text || strlen(text) >= sizeof(t))
        return -1;
    str_copy(t, sizeof(t), text);
    size_t n = strlen(t);
    while (n > 0 && isspace((unsigned char)t[n - 1]))
        t[--n] = 0;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)t[i] <= 0x20 || (unsigned char)t[i] == 0x7f)
            return -1;
    const char *p = t;
    int scheme = 0;
    if (strncasecmp(p, "https://", 8) == 0 || strncasecmp(p, "http://", 7) == 0) {
        p = strstr(p, "://") + 3;
        scheme = 1;
    }
    if (strncasecmp(p, "www.", 4) == 0)
        p += 4;
    int hub = strncasecmp(p, "github.com/", 11) == 0;
    if (scheme && !hub)
        return parse_direct(t, out);
    if (hub)
        p += 11;
    t[strcspn(t, "?#")] = 0;
    if (!hub) {
        const char *slash = strchr(p, '/');
        if (!slash || !slash[1] || strchr(slash + 1, '/'))
            return -1;
    }
    return parse_repo(p, out);
}

static void plain(const char *s, size_t n, char *out, size_t cap)
{
    size_t o = 0;
    for (size_t i = 0; i < n && o + 1 < cap; i++) {
        if (n - i >= 3 && strncasecmp(s + i, "ps5", 3) == 0) {
            i += 2;
            continue;
        }
        int v = (s[i] == 'v' || s[i] == 'V') && i + 1 < n && isdigit((unsigned char)s[i + 1]);
        size_t d = i + (size_t)v, dots = 0;
        while (d < n && (isdigit((unsigned char)s[d]) || (s[d] == '.' && d + 1 < n && isdigit((unsigned char)s[d + 1]))))
            dots += s[d++] == '.';
        if (d > i && (v || dots)) {
            i = d - 1;
            continue;
        }
        if (isalnum((unsigned char)s[i]))
            out[o++] = (char)tolower((unsigned char)s[i]);
    }
    out[o] = 0;
}

static int side_file(const char *name)
{
    static const char *const words[] = {"ps4", "uninstall", "restore", "remove", "debug", "source", "windows", "win32", "win64", "linux", "macos", "darwin"};
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++)
        for (const char *p = name; *p; p++)
            if (strncasecmp(p, words[i], strlen(words[i])) == 0)
                return 1;
    return 0;
}

int source_file_pick(const char *const *names, int n, const char *repo)
{
    char want[96], have[96];
    const char *r = strrchr(repo, '/');
    r = r ? r + 1 : repo;
    plain(r, strlen(r), want, sizeof(want));
    int top = 0, only = -1, main_files = 0, all = 0, last = -1, same = -1, nsame = 0;
    for (int i = 0; i < n; i++)
        if (source_file_rank(names[i]) > top)
            top = source_file_rank(names[i]);
    if (!top)
        return -1;
    for (int i = 0; i < n; i++) {
        if (source_file_rank(names[i]) != top)
            continue;
        all++;
        last = i;
        if (side_file(names[i]) && !side_file(r))
            continue;
        main_files++;
        only = i;
        plain(names[i], strlen(names[i]) - ext_len(names[i]), have, sizeof(have));
        if (want[0] && strcmp(want, have) == 0) {
            same = i;
            nsame++;
        }
    }
    if (all == 1)
        return last;
    if (main_files == 1)
        return only;
    return nsame == 1 ? same : -2;
}

void source_file_pattern(const char *name, const char *tag, char *out, size_t cap)
{
    const char *ver = tag;
    if ((ver[0] == 'v' || ver[0] == 'V') && isdigit((unsigned char)ver[1]))
        ver++;
    size_t vl = strlen(ver), o = 0;
    size_t stem = strlen(name) - ext_len(name);
    int has_digit = strpbrk(ver, "0123456789") != NULL;
    for (size_t i = 0; name[i] && o + 1 < cap;) {
        size_t skip = 0;
        if (i < stem) {
            size_t d = i, dots = 0;
            while (d < stem && (isdigit((unsigned char)name[d]) || (name[d] == '.' && d > i && isdigit((unsigned char)name[d + 1]))))
                dots += name[d++] == '.';
            if (vl > 1 && has_digit && vl <= stem - i && strncasecmp(name + i, ver, vl) == 0)
                skip = vl;
            else if (dots || d - i >= DATE_DIGITS)
                skip = d - i;
        }
        if (skip) {
            if (o == 0 || out[o - 1] != '*')
                out[o++] = '*';
            i += skip;
            continue;
        }
        out[o++] = name[i] == '*' ? '?' : name[i];
        i++;
    }
    out[o] = 0;
}

void source_link_id(const char *name, int nth, char *out, size_t cap)
{
    char tail[8] = "";
    if (nth > 1)
        snprintf(tail, sizeof(tail), "-%d", nth % 1000);
    size_t max = cap - 1 - strlen(tail), o = 0;
    for (const char *p = name; *p && o < max; p++) {
        if (isalnum((unsigned char)*p))
            out[o++] = (char)tolower((unsigned char)*p);
        else if (o > 0 && out[o - 1] != '-')
            out[o++] = '-';
    }
    while (o > 0 && out[o - 1] == '-')
        o--;
    out[o] = 0;
    if (!o)
        str_copy(out, cap - strlen(tail), "payload");
    strcat(out, tail);
}
