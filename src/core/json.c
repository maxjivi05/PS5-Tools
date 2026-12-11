#include "json.h"
#include "util.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *p;
    const char *end;
    int depth;
    int err;
} jp;

static jval *parse_value(jp *s);

static void skip_ws(jp *s)
{
    while (s->p < s->end && (*s->p == ' ' || *s->p == '\t' || *s->p == '\n' || *s->p == '\r'))
        s->p++;
}

static jval *jnew(jtype t)
{
    jval *v = calloc(1, sizeof(jval));
    if (v)
        v->t = t;
    return v;
}

static int hex4(const char *p, unsigned *out)
{
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char c = p[i];
        v <<= 4;
        if (c >= '0' && c <= '9')
            v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f')
            v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            v |= (unsigned)(c - 'A' + 10);
        else
            return -1;
    }
    *out = v;
    return 0;
}

static void put_utf8(sbuf *b, unsigned cp)
{
    char t[4];
    if (cp < 0x80) {
        t[0] = (char)cp;
        sb_putn(b, t, 1);
    } else if (cp < 0x800) {
        t[0] = (char)(0xC0 | (cp >> 6));
        t[1] = (char)(0x80 | (cp & 0x3F));
        sb_putn(b, t, 2);
    } else if (cp < 0x10000) {
        t[0] = (char)(0xE0 | (cp >> 12));
        t[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        t[2] = (char)(0x80 | (cp & 0x3F));
        sb_putn(b, t, 3);
    } else {
        t[0] = (char)(0xF0 | (cp >> 18));
        t[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        t[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        t[3] = (char)(0x80 | (cp & 0x3F));
        sb_putn(b, t, 4);
    }
}

static char *parse_string(jp *s)
{
    if (s->p >= s->end || *s->p != '"') {
        s->err = 1;
        return NULL;
    }
    s->p++;
    sbuf b;
    sb_init(&b);
    while (s->p < s->end && *s->p != '"') {
        char c = *s->p++;
        if (c == 0) {
            s->err = 1;
            sb_free(&b);
            return NULL;
        }
        if (c != '\\') {
            sb_putc(&b, c);
            continue;
        }
        if (s->p >= s->end || *s->p == 0)
            break;
        c = *s->p++;
        switch (c) {
        case 'n': sb_putc(&b, '\n'); break;
        case 't': sb_putc(&b, '\t'); break;
        case 'r': sb_putc(&b, '\r'); break;
        case 'b': sb_putc(&b, '\b'); break;
        case 'f': sb_putc(&b, '\f'); break;
        case 'u': {
            unsigned cp;
            if (s->end - s->p < 4 || hex4(s->p, &cp) != 0) {
                s->err = 1;
                sb_free(&b);
                return NULL;
            }
            s->p += 4;
            if (cp >= 0xD800 && cp < 0xDC00 && s->end - s->p >= 6 && s->p[0] == '\\' && s->p[1] == 'u') {
                unsigned lo;
                if (hex4(s->p + 2, &lo) == 0 && lo >= 0xDC00 && lo < 0xE000) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    s->p += 6;
                }
            }
            if (cp == 0 || (cp >= 0xD800 && cp < 0xE000))
                cp = 0xFFFD;
            put_utf8(&b, cp);
            break;
        }
        default: sb_putc(&b, c);
        }
    }
    if (s->p >= s->end || *s->p != '"' || b.oom) {
        s->err = 1;
        sb_free(&b);
        return NULL;
    }
    s->p++;
    return sb_steal(&b);
}

static int lit(jp *s, const char *w)
{
    size_t n = strlen(w);
    if ((size_t)(s->end - s->p) >= n && memcmp(s->p, w, n) == 0) {
        s->p += n;
        return 1;
    }
    return 0;
}

static jval *parse_container(jp *s, int obj)
{
    jval *v = jnew(obj ? J_OBJ : J_ARR);
    if (!v) {
        s->err = 1;
        return NULL;
    }
    if (++s->depth > 64) {
        s->err = 1;
        return v;
    }
    s->p++;
    jval **tail = &v->child;
    skip_ws(s);
    if (s->p < s->end && *s->p == (obj ? '}' : ']')) {
        s->p++;
        s->depth--;
        return v;
    }
    while (!s->err) {
        skip_ws(s);
        char *key = NULL;
        if (obj) {
            key = parse_string(s);
            if (s->err)
                break;
            skip_ws(s);
            if (s->p >= s->end || *s->p != ':') {
                free(key);
                s->err = 1;
                break;
            }
            s->p++;
        }
        jval *item = parse_value(s);
        if (!item) {
            free(key);
            s->err = 1;
            break;
        }
        item->key = key;
        *tail = item;
        tail = &item->next;
        if (s->err)
            break;
        skip_ws(s);
        if (s->p < s->end && *s->p == ',') {
            s->p++;
            continue;
        }
        if (s->p < s->end && *s->p == (obj ? '}' : ']')) {
            s->p++;
            break;
        }
        s->err = 1;
    }
    s->depth--;
    return v;
}

static jval *parse_value(jp *s)
{
    skip_ws(s);
    if (s->p >= s->end) {
        s->err = 1;
        return NULL;
    }
    char c = *s->p;
    if (c == '{')
        return parse_container(s, 1);
    if (c == '[')
        return parse_container(s, 0);
    if (c == '"') {
        char *str = parse_string(s);
        if (!str)
            return NULL;
        jval *v = jnew(J_STR);
        if (!v) {
            free(str);
            s->err = 1;
            return NULL;
        }
        v->s = str;
        return v;
    }
    if (lit(s, "true")) {
        jval *v = jnew(J_BOOL);
        if (v)
            v->b = 1;
        return v;
    }
    if (lit(s, "false"))
        return jnew(J_BOOL);
    if (lit(s, "null"))
        return jnew(J_NULL);
    if (c == '-' || (c >= '0' && c <= '9')) {
        char tmp[64];
        size_t n = 0;
        while (s->p < s->end && *s->p && strchr("+-0123456789.eE", *s->p)) {
            if (n + 1 >= sizeof(tmp)) {
                s->err = 1;
                return NULL;
            }
            tmp[n++] = *s->p++;
        }
        tmp[n] = 0;
        char *e = NULL;
        double d = strtod(tmp, &e);
        if (!e || *e || e == tmp || !__builtin_isfinite(d) || (tmp[0] == '-' && !(tmp[1] >= '0' && tmp[1] <= '9'))) {
            s->err = 1;
            return NULL;
        }
        jval *v = jnew(J_NUM);
        if (!v) {
            s->err = 1;
            return NULL;
        }
        v->n = d;
        return v;
    }
    s->err = 1;
    return NULL;
}

jval *json_parse(const char *text, size_t len)
{
    if (!text)
        return NULL;
    jp s = {text, text + len, 0, 0};
    jval *v = parse_value(&s);
    if (s.err) {
        json_free(v);
        return NULL;
    }
    return v;
}

void json_free(jval *v)
{
    while (v) {
        jval *next = v->next;
        json_free(v->child);
        free(v->s);
        free(v->key);
        free(v);
        v = next;
    }
}

jval *json_get(const jval *obj, const char *key)
{
    if (!obj || obj->t != J_OBJ)
        return NULL;
    for (jval *c = obj->child; c; c = c->next)
        if (c->key && strcmp(c->key, key) == 0)
            return c;
    return NULL;
}

const char *json_str(const jval *obj, const char *key, const char *def)
{
    jval *v = json_get(obj, key);
    return (v && v->t == J_STR) ? v->s : def;
}

double json_num(const jval *obj, const char *key, double def)
{
    jval *v = json_get(obj, key);
    if (v && v->t == J_NUM)
        return v->n;
    if (v && v->t == J_STR && v->s[0])
        return strtod(v->s, NULL);
    return def;
}

long long json_clamp(double v, long long lo, long long hi)
{
    if (__builtin_isnan(v) || v <= (double)lo)
        return lo;
    if (v >= (double)hi)
        return hi;
    return (long long)v;
}

long long json_int(const jval *obj, const char *key, long long def, long long lo, long long hi)
{
    jval *v = json_get(obj, key);
    if (!v || (v->t != J_NUM && !(v->t == J_STR && v->s[0])))
        return def;
    return json_clamp(json_num(obj, key, 0), lo, hi);
}

int json_bool(const jval *obj, const char *key, int def)
{
    jval *v = json_get(obj, key);
    return (v && v->t == J_BOOL) ? v->b : def;
}

int json_len(const jval *arr)
{
    int n = 0;
    if (arr && (arr->t == J_ARR || arr->t == J_OBJ))
        for (jval *c = arr->child; c; c = c->next)
            n++;
    return n;
}
