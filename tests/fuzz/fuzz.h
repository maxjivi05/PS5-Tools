#ifndef PS5T_FUZZ_H
#define PS5T_FUZZ_H

#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <sanitizer/common_interface_defs.h>

#define FZ_MAP (1 << 16)
#define FZ_MAX_CORPUS 4096

static void fz_one(const uint8_t *d, size_t n);
static void fz_seeds(void);

static uint8_t fz_map[FZ_MAP];
static uint8_t fz_virgin[FZ_MAP];
static uint32_t fz_touched[FZ_MAP];
static size_t fz_ntouched;
static uintptr_t fz_prev;
static int fz_tracing;
static uint64_t fz_rng = 0x9e3779b97f4a7c15ull;
static const char *fz_name = "fuzz";
static char fz_outdir[1024] = "build/fuzz/out";
static const uint8_t *fz_cur;
static size_t fz_cur_len;
static size_t fz_maxlen = 4096;
static unsigned fz_timeout = 3;
static const char *const *fz_dict;
static int fz_ndict;

typedef struct {
    uint8_t *d;
    size_t n;
} fz_item;

static fz_item fz_corpus[FZ_MAX_CORPUS];
static int fz_ncorpus;

__attribute__((no_sanitize_coverage)) void __sanitizer_cov_trace_pc(void)
{
    if (!fz_tracing)
        return;
    uintptr_t pc = (uintptr_t)__builtin_return_address(0);
    uintptr_t h = (pc ^ (pc >> 15) ^ (pc >> 31)) & (FZ_MAP - 1);
    uintptr_t i = (h ^ fz_prev) & (FZ_MAP - 1);
    if (!fz_map[i]) {
        fz_map[i] = 1;
        fz_touched[fz_ntouched++] = (uint32_t)i;
    }
    fz_prev = h >> 1;
}

static uint64_t fz_rand(void)
{
    fz_rng ^= fz_rng << 13;
    fz_rng ^= fz_rng >> 7;
    fz_rng ^= fz_rng << 17;
    return fz_rng;
}

static size_t fz_below(size_t n)
{
    return n ? (size_t)(fz_rand() % n) : 0;
}

static uint32_t fz_hash(const uint8_t *d, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++)
        h = (h ^ d[i]) * 16777619u;
    return h;
}

static void fz_save(const char *kind)
{
    char path[1200];
    mkdir(fz_outdir, 0755);
    snprintf(path, sizeof(path), "%s/%s-%s-%08x.bin", fz_outdir, fz_name, kind, fz_cur ? fz_hash(fz_cur, fz_cur_len) : 0);
    FILE *f = fopen(path, "wb");
    if (f) {
        if (fz_cur && fz_cur_len)
            fwrite(fz_cur, 1, fz_cur_len, f);
        fclose(f);
    }
    fprintf(stderr, "\n%s: %s input saved to %s (%zu bytes)\n", fz_name, kind, path, fz_cur_len);
}

static void fz_death(void)
{
    fz_save("crash");
}

static void fz_abrt(int sig)
{
    fz_save("abort");
    signal(sig, SIG_DFL);
    raise(sig);
}

static void fz_alarm(int sig)
{
    (void)sig;
    fz_save("hang");
    _exit(77);
}

static void fz_add(const uint8_t *d, size_t n)
{
    if (n > fz_maxlen)
        n = fz_maxlen;
    fz_item *it;
    if (fz_ncorpus < FZ_MAX_CORPUS) {
        it = &fz_corpus[fz_ncorpus++];
    } else {
        it = &fz_corpus[fz_below(FZ_MAX_CORPUS)];
        free(it->d);
    }
    it->d = malloc(n ? n : 1);
    if (!it->d) {
        it->n = 0;
        return;
    }
    if (n)
        memcpy(it->d, d, n);
    it->n = n;
}

__attribute__((unused)) static void fz_add_seed(const void *d, size_t n)
{
    fz_add((const uint8_t *)d, n);
}

__attribute__((unused)) static void fz_add_str(const char *s)
{
    fz_add((const uint8_t *)s, strlen(s));
}

static int fz_run(const uint8_t *d, size_t n)
{
    fz_ntouched = 0;
    fz_prev = 0;
    fz_cur = d;
    fz_cur_len = n;
    alarm(fz_timeout);
    fz_tracing = 1;
    fz_one(d, n);
    fz_tracing = 0;
    alarm(0);
    int fresh = 0;
    for (size_t k = 0; k < fz_ntouched; k++) {
        uint32_t i = fz_touched[k];
        fz_map[i] = 0;
        if (!fz_virgin[i]) {
            fz_virgin[i] = 1;
            fresh++;
        }
    }
    return fresh;
}

static const char *const fz_numbers[] = {"0", "-0", "1", "-1", "255", "256", "65535", "65536", "2147483647", "2147483648",
                                         "-2147483649", "4294967295", "4294967296", "9223372036854775807",
                                         "9223372036854775808", "18446744073709551615", "18446744073709551616",
                                         "1e308", "1e999", "-1e999", "nan", "inf", "0x7fffffff", "1.5", "077777777777"};

static size_t fz_mutate(uint8_t *b, size_t n, size_t cap)
{
    int rounds = 1 + (int)fz_below(6);
    for (int k = 0; k < rounds; k++) {
        switch (fz_below(13)) {
        case 0:
            if (n)
                b[fz_below(n)] ^= (uint8_t)(1u << fz_below(8));
            break;
        case 1:
            if (n)
                b[fz_below(n)] = (uint8_t)fz_rand();
            break;
        case 2: {
            static const uint8_t v[] = {0, 1, 0x7f, 0x80, 0xff, '/', '.', '\\', '"', '%', '\r', '\n', ' ', ':', ';', '*', '?'};
            if (n)
                b[fz_below(n)] = v[fz_below(sizeof(v))];
            break;
        }
        case 3: {
            size_t len = 1 + fz_below(16);
            if (n + len > cap)
                break;
            size_t at = fz_below(n + 1);
            memmove(b + at + len, b + at, n - at);
            for (size_t i = 0; i < len; i++)
                b[at + i] = (uint8_t)fz_rand();
            n += len;
            break;
        }
        case 4: {
            if (!n)
                break;
            size_t at = fz_below(n);
            size_t len = 1 + fz_below(n - at);
            if (len > 64 && fz_below(2))
                len = 1 + fz_below(64);
            memmove(b + at, b + at + len, n - at - len);
            n -= len;
            break;
        }
        case 5: {
            if (!n)
                break;
            size_t at = fz_below(n);
            size_t len = 1 + fz_below(n - at);
            if (len > 256)
                len = 256;
            size_t reps = 1 + fz_below(fz_below(4) ? 4 : 200);
            for (size_t r = 0; r < reps && n + len <= cap; r++) {
                size_t to = fz_below(n + 1);
                uint8_t tmp[256];
                memcpy(tmp, b + at, len);
                memmove(b + to + len, b + to, n - to);
                memcpy(b + to, tmp, len);
                n += len;
                at = to;
            }
            break;
        }
        case 6: {
            if (!fz_ncorpus)
                break;
            const fz_item *o = &fz_corpus[fz_below((size_t)fz_ncorpus)];
            if (!o->n)
                break;
            size_t from = fz_below(o->n);
            size_t len = 1 + fz_below(o->n - from);
            size_t at = fz_below(n + 1);
            if (at + len > cap)
                len = cap - at;
            memcpy(b + at, o->d + from, len);
            if (at + len > n)
                n = at + len;
            break;
        }
        case 7: {
            if (n < 4)
                break;
            size_t at = fz_below(n - 3);
            static const uint32_t v[] = {0, 1, 4, 5, 0x7f, 0x80, 0xff, 0x100, 0x7fff, 0xffff, 0x10000, 0x7fffffff,
                                         0x80000000u, 0xfffffffeu, 0xffffffffu};
            uint32_t x = v[fz_below(sizeof(v) / sizeof(v[0]))];
            if (fz_below(2)) {
                b[at] = (uint8_t)(x >> 24);
                b[at + 1] = (uint8_t)(x >> 16);
                b[at + 2] = (uint8_t)(x >> 8);
                b[at + 3] = (uint8_t)x;
            } else {
                memcpy(b + at, &x, 4);
            }
            break;
        }
        case 8:
        case 9: {
            const char *t;
            if (fz_ndict && fz_below(3))
                t = fz_dict[fz_below((size_t)fz_ndict)];
            else
                t = fz_numbers[fz_below(sizeof(fz_numbers) / sizeof(fz_numbers[0]))];
            size_t len = strlen(t);
            if (n + len > cap)
                break;
            size_t at = fz_below(n + 1);
            memmove(b + at + len, b + at, n - at);
            memcpy(b + at, t, len);
            n += len;
            break;
        }
        case 10: {
            size_t i = n ? fz_below(n) : 0;
            while (i < n && !(b[i] >= '0' && b[i] <= '9'))
                i++;
            if (i >= n)
                break;
            size_t j = i;
            while (j < n && b[j] >= '0' && b[j] <= '9')
                j++;
            const char *t = fz_numbers[fz_below(sizeof(fz_numbers) / sizeof(fz_numbers[0]))];
            size_t len = strlen(t);
            if (n - (j - i) + len > cap)
                break;
            memmove(b + i + len, b + j, n - j);
            memcpy(b + i, t, len);
            n = n - (j - i) + len;
            break;
        }
        case 11: {
            if (!n)
                break;
            size_t at = fz_below(n);
            size_t len = 1 + fz_below(8);
            for (size_t i = 0; i < len && at + i < n; i++)
                b[at + i] = (uint8_t)(b[at + i] + (fz_below(2) ? 1 : -1));
            break;
        }
        default:
            if (n > 1)
                n = 1 + fz_below(n);
            break;
        }
    }
    return n;
}

static int fz_read_file(const char *path, uint8_t **out, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    size_t cap = 4096, n = 0;
    uint8_t *b = malloc(cap);
    size_t r;
    while (b && (r = fread(b + n, 1, cap - n, f)) > 0) {
        n += r;
        if (n == cap) {
            uint8_t *nb = realloc(b, cap * 2);
            if (!nb) {
                free(b);
                b = NULL;
                break;
            }
            b = nb;
            cap *= 2;
        }
    }
    fclose(f);
    if (!b)
        return -1;
    *out = b;
    *len = n;
    return 0;
}

static int fz_main(int argc, char **argv, const char *name)
{
    fz_name = name;
    double secs = 60;
    unsigned long long max_iters = 0;
    int replay = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-t") && i + 1 < argc)
            secs = atof(argv[++i]);
        else if (!strcmp(argv[i], "-n") && i + 1 < argc)
            max_iters = strtoull(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "-s") && i + 1 < argc)
            fz_rng = strtoull(argv[++i], NULL, 10) * 0x9e3779b97f4a7c15ull + 1;
        else if (!strcmp(argv[i], "-o") && i + 1 < argc)
            snprintf(fz_outdir, sizeof(fz_outdir), "%s", argv[++i]);
        else if (!strcmp(argv[i], "-m") && i + 1 < argc)
            fz_maxlen = (size_t)strtoull(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "-T") && i + 1 < argc)
            fz_timeout = (unsigned)atoi(argv[++i]);
        else if (!strcmp(argv[i], "-r"))
            replay = i + 1;
    }
    __sanitizer_set_death_callback(fz_death);
    signal(SIGALRM, fz_alarm);
    signal(SIGABRT, fz_abrt);
    signal(SIGPIPE, SIG_IGN);
    fz_seeds();
    if (replay) {
        int bad = 0;
        for (int i = replay; i < argc; i++) {
            uint8_t *d;
            size_t n;
            if (fz_read_file(argv[i], &d, &n) != 0) {
                fprintf(stderr, "%s: cannot read %s\n", name, argv[i]);
                bad = 1;
                continue;
            }
            fz_run(d, n);
            free(d);
            fprintf(stderr, "%s: replayed %s ok\n", name, argv[i]);
        }
        return bad;
    }
    if (!fz_ncorpus)
        fz_add_str("");
    int nseed = fz_ncorpus;
    for (int i = 0; i < nseed; i++)
        fz_run(fz_corpus[i].d, fz_corpus[i].n);
    size_t cap = fz_maxlen;
    uint8_t *buf = malloc(cap);
    if (!buf)
        return 1;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    unsigned long long it = 0, added = 0;
    double el = 0, next_report = 10;
    for (;;) {
        const fz_item *src = &fz_corpus[fz_below((size_t)fz_ncorpus)];
        size_t n = src->n > cap ? cap : src->n;
        memcpy(buf, src->d, n);
        n = fz_mutate(buf, n, cap);
        uint8_t *in = malloc(n ? n : 1);
        if (!in)
            break;
        memcpy(in, buf, n);
        if (fz_run(in, n) > 0) {
            fz_add(in, n);
            added++;
        }
        free(in);
        it++;
        if ((it & 63) == 0 || max_iters) {
            clock_gettime(CLOCK_MONOTONIC, &t1);
            el = (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9;
            if (el >= next_report) {
                fprintf(stderr, "%s: %llu execs, %.0f/s, corpus %d (+%llu)\n", name, it, it / el, fz_ncorpus, added);
                next_report += 30;
            }
            if ((max_iters && it >= max_iters) || (!max_iters && el >= secs))
                break;
        }
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    el = (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9;
    size_t edges = 0;
    for (size_t i = 0; i < FZ_MAP; i++)
        edges += fz_virgin[i];
    printf("%s: done %llu execs in %.0fs, corpus %d, edges %zu, no crashes\n", name, it, el, fz_ncorpus, edges);
    free(buf);
    return 0;
}

#define FUZZ_MAIN(name)                     \
    int main(int argc, char **argv)         \
    {                                       \
        return fz_main(argc, argv, name);   \
    }

#endif
