#include "lossless_file.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PACK_MAGIC 0x3150474eu
#define PACK_HEADER 96
#define PACK_SUM_AT 12
#define SECTIONS_MAX 96
#define ENTRIES_MAX 4096u
#define READS_MAX 65536
#define SUBDIR 0x80000000u
#define TYPE_RCDATA 10u
#define TYPE_VERSION 16u
#define FIXED_INFO_AT 40
#define FIXED_INFO_MAGIC 0xfeef04bdu
#define SPIRV_MAGIC 0x07230203u
#define VERSION_BYTES 4096
#define ID_MAX 432u
#define RANGES_MAX 4

typedef enum { SHADER_NONE, SHADER_DXBC, SHADER_SPIRV } shader_format;

typedef struct {
    uint32_t first;
    uint32_t last;
} id_range;

typedef struct {
    const char *name;
    const char *product;
    shader_format format;
    int lsfg3_named;
    id_range lsfg3[RANGES_MAX];
    id_range lsfg4[RANGES_MAX];
    id_range spirv3[RANGES_MAX];
} dll_kind;

static const dll_kind KINDS[LOSSLESS_KINDS] = {
    [LOSSLESS_MAIN] = {.name = "Lossless.dll", .format = SHADER_DXBC, .lsfg3 = {{255, 256}, {280, 302}}, .lsfg4 = {{401, 432}},
                       .spirv3 = {{304, 351}}},
    [LOSSLESS_VK] = {.name = "lsfg-vk.dll", .product = "Lossless Scaling", .format = SHADER_SPIRV, .lsfg3_named = 1,
                     .lsfg3 = {{1, 2}, {3, 26}, {27, 50}, {51, 98}}, .lsfg4 = {{101, 103}, {104, 133}, {134, 163}}},
};

const char *lossless_name(int kind)
{
    return KINDS[kind].name;
}

typedef struct {
    uint32_t rva;
    uint32_t raw;
    uint32_t raw_size;
} pe_section;

typedef struct {
    int fd;
    uint64_t size;
    int reads;
    int nsections;
    pe_section sections[SECTIONS_MAX];
    uint64_t base;
    uint8_t found[ID_MAX + 1];
    uint8_t named;
    char product[64];
    lossless_dll *out;
} pe_file;

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int read_at(int fd, uint64_t off, void *buf, size_t n)
{
    size_t got = 0;
    while (got < n) {
        ssize_t r = pread(fd, (char *)buf + got, n - got, (off_t)(off + got));
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            return -1;
        got += (size_t)r;
    }
    return 0;
}

static int file_size(int fd, uint64_t *size)
{
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0)
        return -1;
    *size = (uint64_t)st.st_size;
    return 0;
}

int lossless_is_pack(int fd)
{
    uint8_t m[4];
    return read_at(fd, 0, m, sizeof(m)) == 0 && le32(m) == PACK_MAGIC;
}

int lossless_pack_ok(int fd)
{
    uint64_t size;
    if (file_size(fd, &size) != 0 || size < PACK_HEADER || size > LOSSLESS_PACK_MAX)
        return 0;
    uint8_t *f = malloc((size_t)size);
    int ok = f && read_at(fd, 0, f, (size_t)size) == 0 && le32(f) == PACK_MAGIC && le32(f + 4) == PACK_HEADER && le32(f + 8) == size &&
             le32(f + 16) != 0 && le32(f + 20) != 0;
    uint32_t sum = 2166136261u;
    for (uint64_t i = 0; ok && i < size; i++)
        sum = (sum ^ (i >= PACK_SUM_AT && i < PACK_SUM_AT + 4 ? 0u : f[i])) * 16777619u;
    ok = ok && sum == le32(f + PACK_SUM_AT);
    free(f);
    return ok;
}

static int pe_read(pe_file *p, uint64_t off, void *buf, size_t n)
{
    if (off > p->size || p->size - off < n || p->reads++ >= READS_MAX)
        return -1;
    return read_at(p->fd, off, buf, n);
}

static int pe_locate(const pe_file *p, uint32_t rva, uint32_t len, uint64_t *off)
{
    for (int i = 0; i < p->nsections; i++) {
        const pe_section *s = &p->sections[i];
        if (rva < s->rva || rva - s->rva >= s->raw_size)
            continue;
        uint32_t rel = rva - s->rva;
        *off = (uint64_t)s->raw + rel;
        return len <= s->raw_size - rel && *off <= p->size && p->size - *off >= len ? 0 : -1;
    }
    return -1;
}

static int pe_open(pe_file *p)
{
    uint8_t b[40];
    if (pe_read(p, 0, b, 2) != 0 || b[0] != 'M' || b[1] != 'Z' || pe_read(p, 0x3c, b, 4) != 0)
        return -1;
    uint64_t pe = le32(b);
    if (pe_read(p, pe, b, 24) != 0 || memcmp(b, "PE\0\0", 4) != 0)
        return -1;
    int n = le16(b + 6);
    uint32_t opt_size = le16(b + 20);
    uint64_t opt = pe + 24;
    if (n < 1 || n > SECTIONS_MAX || pe_read(p, opt, b, 2) != 0)
        return -1;
    uint32_t dirs = le16(b) == 0x10b ? 96 : le16(b) == 0x20b ? 112 : 0;
    if (!dirs || opt_size < dirs)
        return -1;
    for (int i = 0; i < n; i++) {
        if (pe_read(p, opt + opt_size + (uint64_t)i * 40, b, 40) != 0)
            return -1;
        p->sections[i] = (pe_section){.rva = le32(b + 12), .raw = le32(b + 20), .raw_size = le32(b + 16)};
        if (p->sections[i].raw_size && (uint64_t)p->sections[i].raw + p->sections[i].raw_size > p->size)
            return -1;
    }
    p->nsections = n;
    if (opt_size < dirs + 24 || pe_read(p, opt + dirs - 4, b, 4) != 0 || le32(b) < 3 || pe_read(p, opt + dirs + 16, b, 4) != 0 || le32(b) == 0)
        return 1;
    return pe_locate(p, le32(b), 16, &p->base) == 0 ? 0 : 1;
}

static int pe_count(pe_file *p, uint32_t dir, uint32_t *n)
{
    uint8_t b[16];
    if (pe_read(p, p->base + dir, b, sizeof(b)) != 0)
        return -1;
    *n = (uint32_t)le16(b + 12) + le16(b + 14);
    return *n <= ENTRIES_MAX ? 0 : -1;
}

static int pe_entry(pe_file *p, uint32_t dir, uint32_t i, uint32_t *id, uint32_t *to)
{
    uint8_t b[8];
    if (pe_read(p, p->base + dir + 16 + (uint64_t)i * 8, b, sizeof(b)) != 0)
        return -1;
    *id = le32(b);
    *to = le32(b + 4);
    return 0;
}

static size_t wide_text(const uint8_t *p, size_t n, char *out, size_t cap)
{
    size_t i = 0;
    while (2 * i + 1 < n && i + 1 < cap && p[2 * i] && !p[2 * i + 1]) {
        out[i] = (char)p[2 * i];
        i++;
    }
    out[i] = 0;
    return 2 * i;
}

static void take_version(pe_file *p, uint64_t off, uint32_t len)
{
    uint8_t b[VERSION_BYTES];
    size_t n = len < sizeof(b) ? len : sizeof(b);
    if (p->out->version[0] || n < FIXED_INFO_AT + 16 || pe_read(p, off, b, n) != 0 || le32(b + FIXED_INFO_AT) != FIXED_INFO_MAGIC)
        return;
    const uint8_t *v = b + FIXED_INFO_AT;
    snprintf(p->out->version, sizeof(p->out->version), "%u.%u.%u.%u", le16(v + 10), le16(v + 8), le16(v + 14), le16(v + 12));
    for (size_t i = FIXED_INFO_AT; i + 2 < n; i += 2) {
        char word[sizeof(p->product)];
        size_t used = wide_text(b + i, n - i, word, sizeof(word));
        if (strcmp(word, "ProductName") != 0)
            continue;
        for (i += used; i + 1 < n && !b[i] && !b[i + 1];)
            i += 2;
        wide_text(b + i, n - i, p->product, sizeof(p->product));
        return;
    }
}

static void take_shader(pe_file *p, uint8_t *found, uint64_t off, uint32_t len)
{
    uint8_t b[4];
    if (len <= 32 || pe_read(p, off, b, sizeof(b)) != 0)
        return;
    if (memcmp(b, "DXBC", 4) == 0)
        *found = SHADER_DXBC;
    else if (le32(b) == SPIRV_MAGIC && len % 4 == 0)
        *found = SHADER_SPIRV;
}

static int walk_names(pe_file *p, uint32_t type, uint32_t dir)
{
    uint32_t n;
    if (pe_count(p, dir, &n) != 0)
        return -1;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t id, langs, nlangs, lang, leaf;
        if (pe_entry(p, dir, i, &id, &langs) != 0)
            return -1;
        int named = type == TYPE_RCDATA && (id & SUBDIR);
        if (!(langs & SUBDIR) || (!named && id > (type == TYPE_RCDATA ? ID_MAX : SUBDIR - 1)))
            continue;
        if (pe_count(p, langs & ~SUBDIR, &nlangs) != 0)
            return -1;
        for (uint32_t k = 0; k < nlangs; k++) {
            uint8_t b[16];
            uint64_t off;
            if (pe_entry(p, langs & ~SUBDIR, k, &lang, &leaf) != 0)
                return -1;
            if ((leaf & SUBDIR) || pe_read(p, p->base + leaf, b, sizeof(b)) != 0 || le32(b + 4) == 0 || pe_locate(p, le32(b), le32(b + 4), &off) != 0)
                continue;
            if (type == TYPE_VERSION)
                take_version(p, off, le32(b + 4));
            else
                take_shader(p, named ? &p->named : &p->found[id], off, le32(b + 4));
        }
    }
    return 0;
}

static int holds(const pe_file *p, shader_format format, const id_range *r)
{
    int n = 0;
    for (; n < RANGES_MAX && r[n].last; n++)
        for (uint32_t id = r[n].first; id <= r[n].last; id++)
            if (p->found[id] != format)
                return 0;
    return n > 0;
}

int lossless_pack_sized(int fd, uint32_t width, uint32_t height)
{
    uint8_t size[8];
    return read_at(fd, 16, size, sizeof(size)) == 0 && le32(size) == width && le32(size + 4) == height;
}

const char *lossless_dll_read(int fd, lossless_dll *out)
{
    memset(out, 0, sizeof(*out));
    pe_file p = {.fd = fd, .out = out};
    if (file_size(fd, &p.size) != 0)
        return "lossless.not_dll";
    if (p.size > LOSSLESS_DLL_MAX)
        return "lossless.too_large";
    out->size = p.size;
    int rc = pe_open(&p);
    if (rc < 0)
        return "lossless.not_dll";
    uint32_t n = 0;
    if (rc > 0 || pe_count(&p, 0, &n) != 0)
        return "lossless.not_lossless";
    for (uint32_t i = 0; i < n; i++) {
        uint32_t type, dir;
        if (pe_entry(&p, 0, i, &type, &dir) != 0)
            return "lossless.not_lossless";
        if ((type == TYPE_RCDATA || type == TYPE_VERSION) && (dir & SUBDIR) && walk_names(&p, type, dir & ~SUBDIR) != 0)
            return "lossless.not_lossless";
    }
    for (int i = 0; i < LOSSLESS_KINDS; i++) {
        const dll_kind *k = &KINDS[i];
        if (k->product && strcmp(k->product, p.product) != 0)
            continue;
        out->kind = i;
        out->lsfg3 = holds(&p, k->format, k->lsfg3) && (!k->lsfg3_named || p.named == k->format);
        out->lsfg4 = holds(&p, k->format, k->lsfg4);
        out->convert3 = k->format == SHADER_SPIRV ? out->lsfg3 : out->lsfg3 && holds(&p, SHADER_SPIRV, k->spirv3);
        out->convert4 = k->format == SHADER_SPIRV && out->lsfg4;
        if (out->lsfg3 || out->lsfg4)
            return NULL;
    }
    return "lossless.not_lossless";
}
