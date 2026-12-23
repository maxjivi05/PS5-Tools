#include "setup_rules.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define LINES_MAX 1024
#define APPEND_WAIT_MS 30000
#define SMP_HIGHEST 0x1442

static const kstuff_rule g_kstuff[] = {
    {0x0100, 0x1160, "kstuff", KSTUFF_TRUSTED, {"kstuff-ng", "kstuff-dr"}},
    {0x1200, 0x1360, "kstuff-ng", KSTUFF_UNPROVEN, {"kstuff-dr", "kstuff-ng-p2k"}},
    {0x1400, 0x1410, "kstuff-ng-notf", KSTUFF_TEST, {NULL, NULL}},
};

static const mount_rule g_mounters[] = {
    {0, "shadowmountplus", "ShadowMountPlus"},
    {0x1400, "kraken-mount", "Kraken Mount"},
};

static const setup_goal g_goals[] = {
    {"apps", 1, 0},
    {"games", 1, 1},
    {"none", 0, 0},
};

const setup_order g_setup_order = {"shadowmountplus", "kstuff", 3000};

const kstuff_rule *setup_kstuff(int firmware)
{
    for (size_t i = 0; i < sizeof(g_kstuff) / sizeof(g_kstuff[0]); i++)
        if (firmware >= g_kstuff[i].lowest && firmware <= g_kstuff[i].highest)
            return &g_kstuff[i];
    return NULL;
}

int setup_is_early(int firmware)
{
    return firmware >= g_mounters[1].lowest;
}

const mount_rule *setup_mounter(int firmware)
{
    return &g_mounters[setup_is_early(firmware)];
}

const mount_rule *setup_mounter_other(const mount_rule *r)
{
    return &g_mounters[r == &g_mounters[0]];
}

int setup_kstuff_fits(const kstuff_rule *r, const char *id)
{
    if (!r)
        return 0;
    if (strcmp(r->id, id) == 0)
        return 1;
    for (size_t i = 0; i < sizeof(r->also) / sizeof(r->also[0]); i++)
        if (r->also[i] && strcmp(r->also[i], id) == 0)
            return 1;
    return 0;
}

static long next_number(const char **p)
{
    char *end;
    if (!isdigit((unsigned char)**p))
        return -1;
    long v = strtol(*p, &end, 10);
    *p = end;
    return v;
}

int setup_smp_fits(int firmware, const char *version)
{
    static const long least[] = {1, 7, 13};
    if (!setup_is_early(firmware))
        return 1;
    if (firmware > SMP_HIGHEST)
        return 0;
    const char *p = version + (*version == 'v' || *version == 'V');
    long major = next_number(&p);
    if (major < 0 || *p++ != '.')
        return 0;
    long minor = next_number(&p);
    if (minor < 0)
        return 0;
    if (major != least[0] || minor != least[1])
        return major > least[0] || (major == least[0] && minor > least[1]);
    p += *p == '-';
    if (strncasecmp(p, "beta", 4) != 0)
        return !*p || *p == '.';
    p += 4;
    return next_number(&p) >= least[2];
}

const setup_goal *setup_goals(int *n)
{
    *n = (int)(sizeof(g_goals) / sizeof(g_goals[0]));
    return g_goals;
}

const setup_goal *setup_goal_find(const char *id)
{
    for (size_t i = 0; i < sizeof(g_goals) / sizeof(g_goals[0]); i++)
        if (strcmp(g_goals[i].id, id) == 0)
            return &g_goals[i];
    return NULL;
}

typedef struct {
    const char *p;
    size_t len;
} text_line;

static int names(const text_line *l, const char *what)
{
    char buf[256];
    size_t n = l->len < sizeof(buf) ? l->len : sizeof(buf) - 1;
    memcpy(buf, l->p, n);
    buf[n] = 0;
    const char *s = buf + strspn(buf, " \t");
    if (!*s || strchr("!#@", *s))
        return 0;
    const char *base = strrchr(s, '/');
    return strncasecmp(base ? base + 1 : s, what, strlen(what)) == 0;
}

static int is_wait(const text_line *l)
{
    size_t i = 0;
    while (i < l->len && (l->p[i] == ' ' || l->p[i] == '\t'))
        i++;
    return i < l->len && l->p[i] == '!';
}

static void put_line(sbuf *out, const text_line *l)
{
    sb_putn(out, l->p, l->len);
    if (!l->len || l->p[l->len - 1] != '\n')
        sb_putc(out, '\n');
}

int setup_order_text(const char *text, sbuf *out)
{
    text_line *l = calloc(LINES_MAX, sizeof(*l));
    int n = 0, first = -1, then = -1;
    const char *p = text;
    for (; l && p && *p && n < LINES_MAX; n++) {
        const char *end = strchr(p, '\n');
        l[n] = (text_line){p, end ? (size_t)(end - p) + 1 : strlen(p)};
        if (first < 0 && names(&l[n], g_setup_order.first))
            first = n;
        if (then < 0 && names(&l[n], g_setup_order.then))
            then = n;
        p = end ? end + 1 : NULL;
    }
    int waits = 0;
    for (int i = first + 1; first >= 0 && i < then; i++)
        waits |= is_wait(&l[i]);
    if (!l || (p && *p) || first < 0 || then < 0 || (first < then && waits)) {
        free(l);
        return 0;
    }
    int late = first > then;
    int skip = late && is_wait(&l[first - 1]) ? first - 1 : first;
    for (int i = 0; i < n; i++) {
        if (late && i == then) {
            put_line(out, &l[first]);
            sb_printf(out, "!%d\n", g_setup_order.wait_ms);
        }
        if (late && (i == first || i == skip))
            continue;
        put_line(out, &l[i]);
        if (!late && i == first)
            sb_printf(out, "!%d\n", g_setup_order.wait_ms);
    }
    free(l);
    return !out->oom;
}

int setup_order_items(autoload_item *items, int n)
{
    int first = -1, then = -1;
    for (int i = 0; i < n; i++) {
        if (first < 0 && strncmp(items[i].id, g_setup_order.first, strlen(g_setup_order.first)) == 0)
            first = i;
        if (then < 0 && strncmp(items[i].id, g_setup_order.then, strlen(g_setup_order.then)) == 0)
            then = i;
    }
    if (first < 0 || then < 0)
        return 0;
    if (first < then) {
        int waited = 0;
        for (int i = first; i < then; i++)
            waited |= items[i].delay_ms > 0;
        if (waited)
            return 0;
        items[first].delay_ms = g_setup_order.wait_ms;
        return 1;
    }
    autoload_item moved = items[first];
    if (items[first - 1].delay_ms == APPEND_WAIT_MS)
        items[first - 1].delay_ms = moved.delay_ms;
    memmove(&items[then + 1], &items[then], (size_t)(first - then) * sizeof(*items));
    moved.delay_ms = g_setup_order.wait_ms;
    items[then] = moved;
    return 1;
}
