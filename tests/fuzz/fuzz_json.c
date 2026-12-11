#include "fuzz.h"
#include "../../src/core/json.h"
#include "../../src/core/util.h"

#include <math.h>

static void emit(sbuf *b, const jval *v, int depth)
{
    if (depth > 200)
        abort();
    switch (v->t) {
    case J_NULL: sb_puts(b, "null"); break;
    case J_BOOL: sb_puts(b, v->b ? "true" : "false"); break;
    case J_NUM:
        if (!isfinite(v->n))
            abort();
        sb_printf(b, "%.17g", v->n);
        break;
    case J_STR: sb_json_str(b, v->s); break;
    default: {
        int obj = v->t == J_OBJ;
        sb_putc(b, obj ? '{' : '[');
        for (const jval *c = v->child; c; c = c->next) {
            if (c != v->child)
                sb_putc(b, ',');
            if (obj) {
                if (!c->key)
                    abort();
                sb_json_str(b, c->key);
                sb_putc(b, ':');
            }
            emit(b, c, depth + 1);
        }
        sb_putc(b, obj ? '}' : ']');
    }
    }
}

static void fz_one(const uint8_t *d, size_t n)
{
    char *copy = malloc(n ? n : 1);
    memcpy(copy, d, n);
    jval *v = json_parse(copy, n);
    if (v) {
        json_len(v);
        json_str(v, "a", NULL);
        json_num(v, "a", 0);
        json_int(v, "a", 7, -100, 100);
        json_bool(v, "a", 0);
        for (const jval *c = v->child; c; c = c->next) {
            json_num(v, c->key ? c->key : "", 0);
            long long x = json_int(v, c->key ? c->key : "", 0, -5, 5);
            if (x < -5 || x > 5)
                abort();
        }
        sbuf b;
        sb_init(&b);
        emit(&b, v, 0);
        jval *w = json_parse(b.p, b.len);
        if (!w)
            abort();
        sbuf b2;
        sb_init(&b2);
        emit(&b2, w, 0);
        if (b.oom || b2.oom || b.len != b2.len || memcmp(b.p, b2.p, b.len) != 0)
            abort();
        sb_free(&b2);
        sb_free(&b);
        json_free(w);
    }
    json_free(v);
    free(copy);
}

static const char *const dict[] = {"{", "}", "[", "]", ",", ":", "\"", "\\u", "\\ud83d", "\\ude00", "\\udc00", "\\u0000",
                                   "\\\"", "true", "false", "null", "1e999", "-", "0.5e-3", "\"k\":", "[[[[[[[[[[",
                                   "{\"a\":{\"a\":"};

static void fz_seeds(void)
{
    fz_dict = dict;
    fz_ndict = (int)(sizeof(dict) / sizeof(dict[0]));
    fz_add_str("{\"a\":1.5,\"b\":\"x\\u00e9\\n\",\"c\":[true,false,null,{\"d\":\"e\"}],\"u\":\"\\ud83d\\ude00\"}");
    fz_add_str("[1,2,3,-4.5e10,\"s\",{\"k\":[]}]");
    fz_add_str("{\"current\":{\"version\":\"v1\",\"sha256\":\"ab\",\"file\":\"v-1.elf\",\"size\":123,\"installed\":1700000000},"
               "\"previous\":null,\"pinned\":false}");
    fz_add_str("{\"localizedParameters\":{\"defaultLanguage\":\"en-US\",\"en-US\":{\"titleName\":\"Game\"}}}");
    fz_add_str("{\"device_code\":\"x\",\"user_code\":\"ABCD\",\"verification_url\":\"https://x\",\"interval\":5,\"expires_in\":900}");
    fz_add_str("\"\\ud800\"");
    fz_add_str("\"\\udc00\\ud800x\"");
    char deep[200];
    memset(deep, '[', sizeof(deep));
    fz_add_seed(deep, sizeof(deep));
}

FUZZ_MAIN("json")
