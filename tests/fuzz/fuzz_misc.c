#include "fuzz.h"
#include "../../src/core/util.h"
#include "../../src/features/games.h"
#include "../../src/features/savedata.h"
#include "../../src/net/https.h"

static char g_root[PS5T_PATH_MAX];

static int ref_glob(const char *p, const char *s, int *budget)
{
    if (--*budget < 0)
        return -1;
    if (*p == 0)
        return *s == 0;
    if (*p == '*') {
        for (;; s++) {
            int r = ref_glob(p + 1, s, budget);
            if (r)
                return r;
            if (*s == 0)
                return 0;
        }
    }
    if (*s == 0)
        return 0;
    if (*p == '?' || *p == *s)
        return ref_glob(p + 1, s + 1, budget);
    return 0;
}

static void do_glob(const char *d, size_t n)
{
    char p[256], s[1024];
    const char *sep = memchr(d, '|', n);
    size_t pl = sep ? (size_t)(sep - d) : n / 2;
    if (pl >= sizeof(p))
        pl = sizeof(p) - 1;
    memcpy(p, d, pl);
    p[pl] = 0;
    const char *rest = sep ? sep + 1 : d + pl;
    size_t sl = (size_t)(d + n - rest);
    if (sl >= sizeof(s))
        sl = sizeof(s) - 1;
    memcpy(s, rest, sl);
    s[sl] = 0;
    int got = glob_match(p, s);
    int budget = 200000;
    int want = ref_glob(p, s, &budget);
    if (want >= 0 && want != got)
        abort();
}

static void do_form(const char *d, size_t n)
{
    char q[1100];
    size_t l = n < sizeof(q) - 1 ? n : sizeof(q) - 1;
    memcpy(q, d, l);
    q[l] = 0;
    static const size_t caps[] = {1, 2, 4, 16, 1024};
    for (size_t i = 0; i < sizeof(caps) / sizeof(caps[0]); i++) {
        char out[1024];
        memset(out, 'Z', sizeof(out));
        if (form_get(q, "path", out, caps[i]) == 0 && strlen(out) >= caps[i])
            abort();
        if (form_get(q, "a", out, caps[i]) == 0 && strlen(out) >= caps[i])
            abort();
        char dec[1024];
        size_t r = url_decode(dec, caps[i], q, l);
        if (r >= caps[i])
            abort();
    }
}

static void do_header(const char *d, size_t n)
{
    https_resp rs;
    https_resp_init(&rs);
    sb_putn(&rs.headers, d, n);
    char out[96];
    if (https_header(&rs, "range", out, sizeof(out)) == 0 && strlen(out) >= sizeof(out))
        abort();
    char tiny[4];
    if (https_header(&rs, "location", tiny, sizeof(tiny)) == 0 && strlen(tiny) >= sizeof(tiny))
        abort();
    int64_t e = https_range_end(&rs);
    if (e < -1 || e == INT64_MAX)
        abort();
    https_resp_free(&rs);
}

static void do_sfo(const uint8_t *d, size_t n)
{
    char p[PS5T_PATH_MAX];
    snprintf(p, sizeof(p), "%s/system_data/priv/appmeta/CUSA00001/param.sfo", g_root);
    FILE *f = fopen(p, "wb");
    if (!f)
        abort();
    fwrite(d, 1, n, f);
    fclose(f);
    char out[64];
    memset(out, 'Z', sizeof(out));
    if (games_sfo_title(p, out, sizeof(out)) == 0 && strlen(out) >= sizeof(out))
        abort();
    char tiny[2];
    if (games_sfo_title(p, tiny, sizeof(tiny)) == 0 && strlen(tiny) >= sizeof(tiny))
        abort();
}

static void do_param(const uint8_t *d, size_t n)
{
    char p[PS5T_PATH_MAX];
    snprintf(p, sizeof(p), "%s/system_data/priv/appmeta/CUSA00001/param.json", g_root);
    FILE *f = fopen(p, "wb");
    if (!f)
        abort();
    fwrite(d, 1, n, f);
    fclose(f);
    char out[128];
    titles_name("CUSA00001", out, sizeof(out));
    if (strlen(out) >= sizeof(out))
        abort();
}

static void fz_one(const uint8_t *d, size_t n)
{
    if (!n)
        return;
    const char *s = (const char *)d + 1;
    size_t l = n - 1;
    switch (d[0] % 5) {
    case 0: do_glob(s, l); break;
    case 1: do_form(s, l); break;
    case 2: do_header(s, l); break;
    case 3: do_sfo(d + 1, l); break;
    default: do_param(d + 1, l); break;
    }
}

static void sfo_seed(void)
{
    uint8_t b[96];
    memset(b, 0, sizeof(b));
    memcpy(b, "\0PSF", 4);
    b[4] = 1;
    b[5] = 1;
    uint32_t keys = 20 + 16, vals = keys + 8, cnt = 1;
    memcpy(b + 8, &keys, 4);
    memcpy(b + 12, &vals, 4);
    memcpy(b + 16, &cnt, 4);
    b[20] = 0;
    b[22] = 2;
    b[23] = 4;
    uint32_t len = 5, max = 8;
    memcpy(b + 24, &len, 4);
    memcpy(b + 28, &max, 4);
    memcpy(b + keys, "TITLE", 6);
    memcpy(b + vals, "Game", 5);
    uint8_t seed[97];
    seed[0] = 3;
    memcpy(seed + 1, b, sizeof(b));
    fz_add_seed(seed, sizeof(seed));
}

static const char *const dict[] = {"*", "?", "|", "%2F", "%00", "%", "path=", "a=", "&", "range: bytes=0-", "Range:",
                                   "location: ", "\r\n", "TITLE", "\0PSF", "localizedParameters", "defaultLanguage",
                                   "titleName", "en-US"};

static void fz_seeds(void)
{
    char cwd[512];
    if (!getcwd(cwd, sizeof(cwd)))
        abort();
    snprintf(g_root, sizeof(g_root), "%s/build/fuzz/work/misc-%d", cwd, (int)getpid());
    char p[PS5T_PATH_MAX];
    snprintf(p, sizeof(p), "%s/system_data/priv/appmeta/CUSA00001", g_root);
    fs_mkdirs(p, 0755);
    ps5t_set_root(g_root);
    fz_dict = dict;
    fz_ndict = (int)(sizeof(dict) / sizeof(dict[0]));
    fz_maxlen = 4096;
    static const char g1[] = "\x00kstuff*.elf|kstuff-1.5.elf";
    static const char g2[] = "\x00*a*a*a*a*a*a*a*a*a*a*a*a*a*a*b|aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    fz_add_seed(g1, sizeof(g1) - 1);
    fz_add_seed(g2, sizeof(g2) - 1);
    fz_add_seed("\x01path=%2Fdata%2Fx&a=1+2&b", 26);
    fz_add_str("\x02HTTP/1.1 308 Resume\r\nRange: bytes=0-524287\r\nLocation: https://x/y\r\n\r\n");
    fz_add_str("\x04{\"localizedParameters\":{\"defaultLanguage\":\"de-DE\",\"de-DE\":{\"titleName\":\"Spiel\"},\"en-US\":{\"titleName\":\"Game\"}}}");
    sfo_seed();
}

FUZZ_MAIN("misc")
