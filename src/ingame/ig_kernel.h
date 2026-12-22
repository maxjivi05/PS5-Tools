#ifndef PS5T_IG_KERNEL_H
#define PS5T_IG_KERNEL_H

#include <stddef.h>
#include <stdint.h>

#define IG_PROCS_MAX 2048
#define IG_MODULES_MAX 512
#define IG_DEPTH_MAX 4096
#define IG_GAPS_MAX 64
#define IG_GAP_ALIGN 0x200000ull
#define IG_SYMBOLS_MAX (8u << 20)
#define IG_SECTIONS 4

typedef struct {
    void *ctx;
    int (*read)(void *ctx, uint64_t at, void *buf, size_t bytes);
    uint64_t pid_at;
    uint64_t vmspace_at;
    uint64_t root_at;
    uint64_t pmap_at;
} ig_kernel;

typedef struct {
    uint64_t start;
    uint64_t bytes;
} ig_section;

typedef struct {
    const char *library;
    char nid[12];
    uint64_t at;
} ig_symbol;

typedef struct {
    uint64_t entry;
    uint64_t start;
    uint64_t end;
    int prot;
} ig_entry;

typedef struct {
    uint64_t tables;
    uint64_t root;
} ig_pages;

int ig_kernel_ptr(uint64_t p);
int ig_kernel_proc(const ig_kernel *k, uint64_t all, int pid, uint64_t *proc);
int ig_kernel_survey(const ig_kernel *k, uint64_t proc, ig_section sections[IG_SECTIONS], ig_symbol *symbols, int count);
int ig_kernel_entry(const ig_kernel *k, uint64_t proc, uint64_t at, uint64_t bytes, ig_entry *out);
uint64_t ig_kernel_gap(const ig_kernel *k, uint64_t proc, uint64_t from, uint64_t limit, uint64_t bytes);
int ig_kernel_pages(const ig_kernel *k, uint64_t proc, ig_pages *out);
int ig_kernel_translate(const ig_kernel *k, const ig_pages *p, uint64_t at, uint64_t *kaddr, size_t *room);

#endif
