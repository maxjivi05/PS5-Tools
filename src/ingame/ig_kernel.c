#include "ig_kernel.h"
#include "ig_abi.h"

#include <stdlib.h>
#include <string.h>

#define KERNEL_FROM 0xffff800000000000ull
#define KERNEL_TO 0xfffffffffffff000ull
#define RAM_MAX (32ull << 30)
#define MODULES_AT 0x3e8
#define GAME_HANDLE 0
#define SMALL_PAGE 0x1000u
#define PATH_BYTES 1024u
#define PATH_PIECE 256u
#define ENTRY_LEFT 0x10
#define ENTRY_PROT 0x64
#define TABLES_AT 0x20
#define ROOT_AT 0x28
#define FRAME 0x000ffffffffff000ull
#define PRESENT 1u
#define LARGE 0x80u
#define SYMBOL_BYTES 24u

typedef struct {
    uint64_t next;
    uint64_t path;
    uint64_t unknown0[2];
    uint32_t references;
    uint32_t pad;
    uint64_t handle;
    uint64_t base;
    uint64_t bytes;
    uint64_t sections;
    uint64_t section_count;
    uint64_t unknown1[31];
    uint64_t dynamic;
} module_record;

typedef struct {
    uint64_t unknown[5];
    uint64_t symbols;
    uint64_t symbols_bytes;
    uint64_t strings;
    uint64_t strings_bytes;
} dynamic_record;

typedef struct {
    uint64_t owner;
    uint64_t start;
    uint64_t bytes;
} section_record;

typedef struct {
    uint32_t name;
    uint32_t info;
    uint64_t value;
    uint64_t bytes;
} symbol_record;

_Static_assert(offsetof(module_record, dynamic) == 0x148, "module record");
_Static_assert(offsetof(dynamic_record, symbols) == 0x28 && sizeof(symbol_record) == SYMBOL_BYTES, "symbol records");

int ig_kernel_ptr(uint64_t p)
{
    return p >= KERNEL_FROM && p < KERNEL_TO && p % 8 == 0;
}

static int get(const ig_kernel *k, uint64_t at, void *buf, size_t bytes)
{
    return ig_kernel_ptr(at & ~7ull) && bytes <= KERNEL_TO - at ? k->read(k->ctx, at, buf, bytes) : -1;
}

static int get_ptr(const ig_kernel *k, uint64_t at, uint64_t *p)
{
    *p = 0;
    return get(k, at, p, sizeof(*p)) == 0 && ig_kernel_ptr(*p) ? 0 : -1;
}

int ig_kernel_proc(const ig_kernel *k, uint64_t all, int pid, uint64_t *proc)
{
    uint64_t at = 0;
    if (get(k, all, &at, sizeof(at)) != 0)
        return -1;
    for (int i = 0; i < IG_PROCS_MAX && at; i++) {
        int32_t seen = 0;
        if (!ig_kernel_ptr(at) || get(k, at + k->pid_at, &seen, sizeof(seen)) != 0)
            return -1;
        if (seen == pid) {
            *proc = at;
            return 0;
        }
        if (get(k, at, &at, sizeof(at)) != 0)
            return -1;
    }
    return -1;
}

static int get_name(const ig_kernel *k, uint64_t at, char *name)
{
    size_t done = 0;
    memset(name, 0, PATH_BYTES + 1);
    while (done < PATH_BYTES) {
        size_t n = SMALL_PAGE - (size_t)((at + done) % SMALL_PAGE);
        n = n < PATH_PIECE ? n : PATH_PIECE;
        n = n < PATH_BYTES - done ? n : PATH_BYTES - done;
        if (get(k, at + done, name + done, n) != 0)
            return -1;
        if (memchr(name + done, 0, n))
            return 0;
        done += n;
    }
    return -1;
}

static int get_sections(const ig_kernel *k, const module_record *m, ig_section *out)
{
    section_record list[IG_SECTIONS];
    uint64_t at = m->base, end = m->base + m->bytes;
    if ((uint32_t)m->section_count != IG_SECTIONS || !m->base || !m->bytes || end < at || !ig_kernel_ptr(m->sections) ||
        get(k, m->sections, list, sizeof(list)) != 0)
        return -1;
    for (int i = 0; i < IG_SECTIONS; i++) {
        const section_record *s = &list[i];
        if (s->start < at || s->start >= end || s->start % IG_PAGE || !s->bytes || s->bytes > end - s->start)
            return -1;
        out[i] = (ig_section){s->start, s->bytes};
        at = s->start + s->bytes;
    }
    return 0;
}

static int resolve(const ig_kernel *k, uint64_t at, const module_record *m, const char *library, ig_symbol *symbols, int count)
{
    module_record again;
    dynamic_record d;
    if (!ig_kernel_ptr(m->dynamic) || get(k, m->dynamic, &d, sizeof(d)) != 0 || !ig_kernel_ptr(d.symbols & ~7ull) ||
        !ig_kernel_ptr(d.strings & ~7ull) || !d.symbols_bytes || !d.strings_bytes || d.symbols_bytes > IG_SYMBOLS_MAX || d.strings_bytes > IG_SYMBOLS_MAX ||
        get(k, at, &again, sizeof(again)) != 0 || again.base != m->base || again.dynamic != m->dynamic || again.handle != m->handle)
        return -1;
    uint8_t *list = malloc(d.symbols_bytes), *strings = malloc(d.strings_bytes);
    int rc = list && strings && get(k, d.symbols, list, d.symbols_bytes) == 0 && get(k, d.strings, strings, d.strings_bytes) == 0 ? 0 : -1;
    for (size_t i = 0; rc == 0 && i < d.symbols_bytes / SYMBOL_BYTES; i++) {
        symbol_record s;
        memcpy(&s, list + i * SYMBOL_BYTES, sizeof(s));
        if (!s.value || s.value >= m->bytes || (uint64_t)s.name + 11 > d.strings_bytes)
            continue;
        for (int w = 0; w < count; w++)
            if (!symbols[w].at && strcmp(symbols[w].library, library) == 0 && memcmp(symbols[w].nid, strings + s.name, 11) == 0)
                symbols[w].at = m->base + s.value;
    }
    free(list);
    free(strings);
    return rc;
}

static int wanted(const char *file, const ig_symbol *symbols, int count)
{
    for (int i = 0; i < count; i++)
        if (strcmp(symbols[i].library, file) == 0)
            return 1;
    return 0;
}

int ig_kernel_survey(const ig_kernel *k, uint64_t proc, ig_section sections[IG_SECTIONS], ig_symbol *symbols, int count)
{
    uint64_t head = 0, first = 0, at;
    int game = 0, ended = 0;
    for (int i = 0; i < count; i++)
        symbols[i].at = 0;
    if (!ig_kernel_ptr(proc) || get_ptr(k, proc + MODULES_AT, &head) != 0 || get_ptr(k, head, &first) != 0)
        return -1;
    at = first;
    for (int i = 0; i < IG_MODULES_MAX && !ended; i++) {
        module_record m;
        char path[PATH_BYTES + 1];
        if (!ig_kernel_ptr(at) || get(k, at, &m, sizeof(m)) != 0)
            return -1;
        if ((uint32_t)m.handle == GAME_HANDLE && !game) {
            if (get_sections(k, &m, sections) != 0)
                return -1;
            game = 1;
        } else {
            if (get_name(k, m.path, path) != 0)
                return -1;
            const char *file = strrchr(path, '/');
            file = file ? file + 1 : path;
            if (wanted(file, symbols, count) && resolve(k, at, &m, file, symbols, count) != 0)
                return -1;
        }
        at = m.next;
        ended = !at;
    }
    uint64_t head_now = 0, first_now = 0;
    if (!ended || !game || get_ptr(k, proc + MODULES_AT, &head_now) != 0 || get_ptr(k, head_now, &first_now) != 0 || head_now != head || first_now != first)
        return -1;
    return 0;
}

int ig_kernel_entry(const ig_kernel *k, uint64_t proc, uint64_t at, uint64_t bytes, ig_entry *out)
{
    uint64_t space = 0, entry = 0;
    if (!ig_kernel_ptr(proc) || !bytes || at + bytes < at || get_ptr(k, proc + k->vmspace_at, &space) != 0 || get(k, space + k->root_at, &entry, sizeof(entry)) != 0)
        return -1;
    for (int i = 0; i < IG_DEPTH_MAX; i++) {
        struct {
            uint64_t left;
            uint64_t right;
            uint64_t start;
            uint64_t end;
        } node;
        uint8_t prot = 0;
        if (!entry)
            return 0;
        if (!ig_kernel_ptr(entry) || get(k, entry + ENTRY_LEFT, &node, sizeof(node)) != 0 || node.start > node.end)
            return -1;
        if (at + bytes <= node.start) {
            entry = node.left;
        } else if (at >= node.end) {
            entry = node.right;
        } else {
            if (get(k, entry + ENTRY_PROT, &prot, sizeof(prot)) != 0)
                return -1;
            *out = (ig_entry){entry, node.start, node.end, prot};
            return 1;
        }
    }
    return -1;
}

uint64_t ig_kernel_gap(const ig_kernel *k, uint64_t proc, uint64_t from, uint64_t limit, uint64_t bytes)
{
    for (int i = 0; i < IG_GAPS_MAX && from && bytes <= limit && from <= limit - bytes; i++) {
        ig_entry e;
        int rc = ig_kernel_entry(k, proc, from, bytes, &e);
        if (rc == 0)
            return from;
        if (rc < 0 || e.end <= from || e.end > limit)
            return 0;
        from = (e.end + IG_GAP_ALIGN - 1) & ~(IG_GAP_ALIGN - 1);
    }
    return 0;
}

int ig_kernel_pages(const ig_kernel *k, uint64_t proc, ig_pages *out)
{
    uint64_t space = 0, tables = 0, root = 0;
    if (!k->pmap_at || !ig_kernel_ptr(proc) || get_ptr(k, proc + k->vmspace_at, &space) != 0 || get_ptr(k, space + k->pmap_at + TABLES_AT, &tables) != 0 ||
        get(k, space + k->pmap_at + ROOT_AT, &root, sizeof(root)) != 0)
        return -1;
    root &= FRAME;
    if (!root || root >= RAM_MAX || tables % SMALL_PAGE || !ig_kernel_ptr(tables - root))
        return -1;
    *out = (ig_pages){tables - root, root};
    return 0;
}

int ig_kernel_translate(const ig_kernel *k, const ig_pages *p, uint64_t at, uint64_t *kaddr, size_t *room)
{
    uint64_t frame = p->root;
    if (!p->tables || at >> 47)
        return -1;
    for (int shift = 39; shift >= 12; shift -= 9) {
        uint64_t e = 0, size = 1ull << shift;
        if (get(k, p->tables + frame + (at >> shift & 511) * 8, &e, sizeof(e)) != 0 || !(e & PRESENT))
            return -1;
        frame = e & FRAME;
        if (frame >= RAM_MAX)
            return -1;
        if (shift > 12 && !(e & LARGE && shift < 39))
            continue;
        frame &= ~(size - 1);
        *kaddr = p->tables + frame + (at & (size - 1));
        *room = (size_t)(size - (at & (size - 1)));
        return 0;
    }
    return -1;
}
