#include "smp_ini.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>

#define LINE_MAX_BYTES 4096

typedef struct {
    int header;
    char section[128];
    char key[64];
    char value[256];
    char comment[512];
} ini_line;

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t' || *s == '\r')
        s++;
    size_t n = strlen(s);
    while (n && strchr(" \t\r", s[n - 1]))
        s[--n] = 0;
    return s;
}

static int read_value(char *v, ini_line *out)
{
    char *rest = NULL;
    if (*v == '"') {
        size_t n = 0;
        char *p = v + 1;
        for (; *p && *p != '"'; p++) {
            if (*p == '\\' && *++p != '\\' && *p != '"')
                return -1;
            if (n + 1 < sizeof(out->value))
                out->value[n++] = *p;
        }
        if (*p != '"')
            return -1;
        rest = trim(p + 1);
        if (*rest && !strchr("#;", *rest))
            return -1;
    } else {
        rest = strpbrk(v, "#;");
        if (rest) {
            str_copy(out->comment, sizeof(out->comment), rest);
            *rest = 0;
        }
        str_copy(out->value, sizeof(out->value), trim(v));
        return 0;
    }
    str_copy(out->comment, sizeof(out->comment), rest);
    return 0;
}

static int read_line(const char *p, size_t len, char *section, size_t scap, ini_line *out)
{
    char buf[LINE_MAX_BYTES];
    memset(out, 0, sizeof(*out));
    if (len >= sizeof(buf))
        return -1;
    memcpy(buf, p, len);
    buf[len] = 0;
    char *s = trim(buf);
    if (*s == '[') {
        char *end = strchr(s, ']');
        if (!end)
            return -1;
        char *tail = trim(end + 1);
        if (*tail && !strchr("#;", *tail))
            return -1;
        *end = 0;
        str_copy(section, scap, trim(s + 1));
        out->header = 1;
        if (!section[0])
            return -1;
    } else if (*s && !strchr("#;", *s)) {
        char *eq = strchr(s, '=');
        if (!eq || eq == s)
            return -1;
        *eq = 0;
        str_copy(out->key, sizeof(out->key), trim(s));
        if (read_value(trim(eq + 1), out) != 0)
            return -1;
    }
    str_copy(out->section, sizeof(out->section), section);
    return 0;
}

static int is_key(const ini_line *l, const char *section, const char *key)
{
    return l->key[0] && strcasecmp(l->section, section) == 0 && strcasecmp(l->key, key) == 0;
}

static int read_bool(const char *v)
{
    static const char *const yes[] = {"on", "true", "yes", "1"}, *const no[] = {"off", "false", "no", "0"};
    for (int i = 0; i < 4; i++)
        if (strcasecmp(v, yes[i]) == 0)
            return 1;
        else if (strcasecmp(v, no[i]) == 0)
            return 0;
    return -1;
}

void smp_ini_defaults(smp_config *c, smp_state state)
{
    memset(c, 0, sizeof(*c));
    c->state = state;
    c->port = SMP_DEFAULT_PORT;
    c->enabled = 1;
    c->fakelib = 1;
    str_copy(c->bind, sizeof(c->bind), "0.0.0.0");
}

void smp_ini_parse(const char *text, smp_config *out)
{
    char section[128] = "";
    int version = 0, broken = 0;
    smp_ini_defaults(out, SMP_READY);
    for (const char *p = text; p && *p;) {
        const char *end = strchr(p, '\n');
        ini_line l;
        struct in_addr a;
        if (read_line(p, end ? (size_t)(end - p) : strlen(p), section, sizeof(section), &l) != 0) {
            broken = 1;
        } else if (is_key(&l, "config", "version")) {
            version = strcmp(l.value, "2") == 0;
        } else if (is_key(&l, "api", "bind_address")) {
            broken |= inet_pton(AF_INET, l.value, &a) != 1;
            str_copy(out->bind, sizeof(out->bind), l.value);
        } else if (is_key(&l, "api", "port")) {
            out->port = atoi(l.value);
            broken |= out->port < 1 || out->port > 65535;
        } else if (is_key(&l, "api", "enabled")) {
            out->enabled = read_bool(l.value);
            broken |= out->enabled < 0;
        } else if (is_key(&l, "fakelib", "enabled")) {
            out->fakelib = read_bool(l.value);
            broken |= out->fakelib < 0;
        }
        p = end ? end + 1 : NULL;
    }
    if (!version)
        out->state = SMP_LEGACY;
    else if (broken)
        out->state = SMP_BROKEN;
}

void smp_ini_bind_local(const char *text, sbuf *out)
{
    if (!text) {
        sb_puts(out, "[config]\nversion = 2\n\n[api]\nbind_address = " SMP_LOCAL "\n");
        return;
    }
    char section[128] = "";
    int present = 0, headed = 0;
    for (int pass = 0; pass < 2; pass++) {
        section[0] = 0;
        for (const char *p = text; p && *p;) {
            const char *end = strchr(p, '\n');
            size_t body = end ? (size_t)(end - p) : strlen(p);
            const char *eol = body && p[body - 1] == '\r' ? "\r\n" : "\n";
            ini_line l;
            int ok = read_line(p, body, section, sizeof(section), &l) == 0;
            int bind = ok && is_key(&l, "api", "bind_address");
            if (pass == 0) {
                present |= bind;
            } else if (bind) {
                sb_printf(out, "bind_address = " SMP_LOCAL "%s%s%s", l.comment[0] ? " " : "", l.comment, eol);
            } else {
                sb_putn(out, p, body);
                sb_puts(out, end || !(ok && l.header) ? end ? "\n" : "" : eol);
                if (ok && l.header && !headed && !present && strcasecmp(l.section, "api") == 0) {
                    headed = 1;
                    sb_printf(out, "bind_address = " SMP_LOCAL "%s", eol);
                }
            }
            p = end ? end + 1 : NULL;
        }
    }
    if (!present && !headed)
        sb_printf(out, "%s\n[api]\nbind_address = " SMP_LOCAL "\n", out->len && out->p[out->len - 1] != '\n' ? "\n" : "");
}
