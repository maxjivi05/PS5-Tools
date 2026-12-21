#include "bootlog.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EVENTS_MAX 4096
#define SEEN_SLACK_S 180
#define BOOT_LINE_SLACK_S 600

typedef enum { EV_BOOT, EV_DOWN, EV_REST } ev_kind;

typedef struct {
    ev_kind kind;
    int64_t at;
} event;

static int64_t days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    int era = y / 400;
    int yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + doe - 719468;
}

static int parse_line(const char *line, size_t len, event *out)
{
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    static const struct {
        const char *text;
        ev_kind kind;
    } known[] = {{"Boot up", EV_BOOT}, {"Shutdown", EV_DOWN}, {"Enter main-on-standby", EV_REST}, {"Suspend for", EV_REST}, {"Resume (", EV_REST}};
    char buf[160], mon[4], sign;
    int d, y, hh, mm, ss, zone, used = 0;
    if (len >= sizeof(buf))
        len = sizeof(buf) - 1;
    memcpy(buf, line, len);
    buf[len] = 0;
    if (sscanf(buf, "%*3s, %2d %3s %4d %2d:%2d:%2d %c%4d %n", &d, mon, &y, &hh, &mm, &ss, &sign, &zone, &used) != 8 || used == 0)
        return -1;
    const char *m = strstr(months, mon);
    if (!m || (m - months) % 3 != 0 || y < 1970 || d < 1 || d > 31 || (sign != '+' && sign != '-') || zone < 0)
        return -1;
    for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
        if (strncmp(buf + used, known[i].text, strlen(known[i].text)) != 0)
            continue;
        int64_t off = (zone / 100) * 3600 + (zone % 100) * 60;
        out->kind = known[i].kind;
        out->at = days_from_civil(y, (int)((m - months) / 3) + 1, d) * 86400 + hh * 3600 + mm * 60 + ss - (sign == '-' ? -off : off);
        return 0;
    }
    return -1;
}

static event *parse(const char *log, int *count)
{
    *count = 0;
    event *ev = log ? calloc(EVENTS_MAX, sizeof(*ev)) : NULL;
    int n = 0;
    for (const char *p = log; ev && p && *p;) {
        const char *end = strchr(p, '\n');
        if (n == EVENTS_MAX) {
            memmove(ev, ev + EVENTS_MAX / 2, (EVENTS_MAX / 2) * sizeof(*ev));
            n = EVENTS_MAX / 2;
        }
        if (parse_line(p, end ? (size_t)(end - p) : strlen(p), &ev[n]) == 0)
            n++;
        p = end ? end + 1 : NULL;
    }
    *count = n;
    return ev;
}

bootlog_verdict bootlog_after(const char *log, int64_t at)
{
    int n, from = -1;
    event *ev = parse(log, &n);
    for (int i = 0; i < n; i++)
        if (ev[i].kind == EV_BOOT && ev[i].at <= at)
            from = i;
    bootlog_verdict v = from < 0 ? BOOTLOG_UNKNOWN : BOOTLOG_RUNNING;
    for (int i = from + 1; from >= 0 && i < n && v == BOOTLOG_RUNNING; i++) {
        if (ev[i].kind == EV_BOOT)
            v = BOOTLOG_CRASH;
        else if (ev[i].at >= at)
            v = BOOTLOG_CLEAN;
    }
    free(ev);
    return v;
}

int bootlog_short_boots(const char *log, int64_t boot, int64_t seen, int64_t max_s)
{
    int n, cur = -1, count = 0;
    event *ev = parse(log, &n);
    for (int i = 0; i < n; i++)
        if (ev[i].kind == EV_BOOT)
            cur = i;
    if (cur >= 0 && llabs((long long)(ev[cur].at - boot)) <= BOOT_LINE_SLACK_S)
        while (cur > 0 && ev[cur - 1].kind == EV_BOOT) {
            int64_t up = ev[cur].at - ev[cur - 1].at;
            if (up < 0 || up > max_s || llabs((long long)(ev[cur - 1].at - seen)) <= SEEN_SLACK_S)
                break;
            count++;
            cur--;
        }
    free(ev);
    return count;
}
