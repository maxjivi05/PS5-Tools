#include "https.h"

#include <ctype.h>
#include <string.h>
#include <strings.h>

void https_resp_init(https_resp *rs)
{
    rs->status = 0;
    sb_init(&rs->body);
    sb_init(&rs->headers);
}

void https_resp_free(https_resp *rs)
{
    sb_free(&rs->body);
    sb_free(&rs->headers);
    rs->status = 0;
}

int https_header(const https_resp *rs, const char *name, char *out, size_t cap)
{
    if (!rs->headers.p)
        return -1;
    size_t nl = strlen(name);
    const char *p = rs->headers.p;
    int found = -1;
    while (*p) {
        const char *eol = strpbrk(p, "\r\n");
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        if (len > nl && p[nl] == ':' && strncasecmp(p, name, nl) == 0) {
            const char *v = p + nl + 1;
            while (v < p + len && isspace((unsigned char)*v))
                v++;
            size_t vl = (size_t)(p + len - v);
            while (vl > 0 && isspace((unsigned char)v[vl - 1]))
                vl--;
            if (vl >= cap) {
                if (cap)
                    out[0] = 0;
                found = -1;
            } else {
                memcpy(out, v, vl);
                out[vl] = 0;
                found = 0;
            }
        }
        if (!eol)
            break;
        p = eol + 1;
    }
    return found;
}

int64_t https_range_end(const https_resp *rs)
{
    char r[96];
    if (https_header(rs, "range", r, sizeof(r)) != 0 || strncasecmp(r, "bytes=", 6) != 0)
        return -1;
    const char *p = r + 6;
    int64_t first = 0, last = 0;
    if (*p < '0' || *p > '9')
        return -1;
    for (; *p >= '0' && *p <= '9'; p++) {
        if (first > (INT64_MAX - 9) / 10)
            return -1;
        first = first * 10 + (*p - '0');
    }
    if (*p++ != '-' || *p < '0' || *p > '9')
        return -1;
    for (; *p >= '0' && *p <= '9'; p++) {
        if (last > (INT64_MAX - 9) / 10 - 1)
            return -1;
        last = last * 10 + (*p - '0');
    }
    return *p || last < first ? -1 : last;
}

int https_post_form(const char *url, const char *form, https_resp *rs)
{
    static const char *const hdrs[] = {"Content-Type: application/x-www-form-urlencoded", "Accept: application/json", NULL};
    https_req rq;
    memset(&rq, 0, sizeof(rq));
    rq.method = "POST";
    rq.url = url;
    rq.headers = hdrs;
    rq.body = form;
    rq.body_len = strlen(form);
    rq.max_body = 1 << 20;
    return https_do(&rq, rs);
}
