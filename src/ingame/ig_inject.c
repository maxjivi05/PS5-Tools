#include "ig_inject.h"

#include <stdlib.h>
#include <string.h>

#define PROT_R 1
#define PROT_W 2
#define PROT_X 4
#define SCAN_BYTES (64u << 10)
#define SCAN_MAX (64ull << 20)

enum { HOOK_FLIP, HOOK_REGISTER, HOOK_PAD_READ, HOOK_PAD_STATE, HOOKS };

typedef struct {
    const char *library;
    const char *name;
    size_t call_at;
} import;

static const import g_imports[] = {
    {"libSceAgc.sprx", "sceAgcDcbSetFlip", offsetof(ig_calls, flip)},
    {"libSceVideoOut.sprx", "sceVideoOutRegisterBuffers2", offsetof(ig_calls, register_buffers)},
    {"libScePad.sprx", "scePadRead", offsetof(ig_calls, pad_read)},
    {"libScePad.sprx", "scePadReadState", offsetof(ig_calls, pad_state)},
    {"libSceAgc.sprx", "sceAgcCbNop", offsetof(ig_calls, cb_nop)},
    {"libkernel.sprx", "sceKernelAllocateDirectMemory", offsetof(ig_calls, alloc_direct)},
    {"libkernel.sprx", "sceKernelMapDirectMemory", offsetof(ig_calls, map_direct)},
    {"libkernel.sprx", "sceKernelReleaseDirectMemory", offsetof(ig_calls, release_direct)},
    {"libkernel.sprx", "sceKernelAvailableDirectMemorySize", offsetof(ig_calls, avail_direct)},
    {"libkernel.sprx", "sceKernelGetDirectMemorySize", offsetof(ig_calls, direct_size)},
};

#define IMPORTS (sizeof(g_imports) / sizeof(g_imports[0]))

typedef struct {
    uint64_t at[IG_SLOTS_MAX];
    int prot[IG_SLOTS_MAX];
    uint32_t count;
    uint64_t from;
    uint64_t to;
} hook;

typedef struct {
    const ig_ops *ops;
    ig_inject_result *out;
    hook hooks[HOOKS];
    ig_shared shared;
} work;

static ig_inject_state refuse(work *w, ig_why why, const char *detail)
{
    w->out->why = why;
    size_t n = strlen(detail);
    n = n < sizeof(w->out->detail) ? n : sizeof(w->out->detail) - 1;
    memcpy(w->out->detail, detail, n);
    w->out->detail[n] = 0;
    return IG_INJECT_REFUSED;
}

static int find_symbols(work *w)
{
    for (size_t i = 0; i < IMPORTS; i++) {
        uint64_t at = w->ops->symbol(w->ops->ctx, g_imports[i].library, g_imports[i].name);
        if (!at) {
            refuse(w, IG_WHY_SYMBOLS, g_imports[i].name);
            return -1;
        }
        memcpy((uint8_t *)&w->shared.calls + g_imports[i].call_at, &at, sizeof(at));
        if (i < HOOKS)
            w->hooks[i].from = at;
    }
    return 0;
}

static int find_slots(work *w, const ig_target *t)
{
    if (!t->data || t->data % 8 || !t->data_bytes || t->data_bytes > SCAN_MAX) {
        refuse(w, IG_WHY_ACCESS, "eboot.bin");
        return -1;
    }
    uint64_t *buf = malloc(SCAN_BYTES);
    if (!buf) {
        refuse(w, IG_WHY_ACCESS, "memory");
        return -1;
    }
    int too_many = -1;
    for (uint64_t at = t->data, end = t->data + t->data_bytes; at < end;) {
        size_t n = end - at < SCAN_BYTES ? (size_t)(end - at) : SCAN_BYTES;
        memset(buf, 0, n);
        if (w->ops->read(w->ops->ctx, at, buf, n) != 0) {
            n = n < IG_PAGE ? n : IG_PAGE;
            if (w->ops->read(w->ops->ctx, at, buf, n) != 0)
                memset(buf, 0, n);
        }
        for (size_t i = 0; i < n / 8; i++)
            for (int h = 0; h < HOOKS; h++) {
                hook *k = &w->hooks[h];
                if (buf[i] != k->from)
                    continue;
                if (k->count == IG_SLOTS_MAX)
                    too_many = h;
                else
                    k->at[k->count++] = at + i * 8;
            }
        at += n;
    }
    free(buf);
    if (too_many >= 0) {
        refuse(w, IG_WHY_SYMBOLS, g_imports[too_many].name);
        return -1;
    }
    if (!w->hooks[HOOK_FLIP].count || !w->hooks[HOOK_REGISTER].count) {
        refuse(w, IG_WHY_NO_FLIP, "");
        return -1;
    }
    if (!w->hooks[HOOK_PAD_READ].count && !w->hooks[HOOK_PAD_STATE].count) {
        refuse(w, IG_WHY_NO_PAD, "");
        return -1;
    }
    return 0;
}

static int slots_hold(work *w, int wired)
{
    for (int h = 0; h < HOOKS; h++)
        for (uint32_t i = 0; i < w->hooks[h].count; i++) {
            uint64_t v = 0;
            if (w->ops->held_read(w->ops->ctx, w->hooks[h].at[i], &v, 8) != 0 || v != (wired ? w->hooks[h].to : w->hooks[h].from))
                return 0;
        }
    return 1;
}

static int set_slot(const ig_ops *o, uint64_t at, int prot, uint64_t value)
{
    uint64_t seen = 0;
    int locked = !(prot & PROT_W);
    if (locked && o->protect(o->ctx, at, 8, prot | PROT_W) != 0)
        return -1;
    int bad = o->held_write(o->ctx, at, &value, 8) != 0;
    if (locked && o->protect(o->ctx, at, 8, prot) != 0)
        bad = 1;
    return bad || o->held_read(o->ctx, at, &seen, 8) != 0 || seen != value ? -1 : 0;
}

static int wire(work *w)
{
    int bad = 0;
    for (int h = 0; h < HOOKS; h++)
        for (uint32_t i = 0; i < w->hooks[h].count; i++) {
            int prot = w->ops->protection(w->ops->ctx, w->hooks[h].at[i], 8);
            if (prot < 0 || prot & PROT_X)
                return -1;
            w->hooks[h].prot[i] = prot;
        }
    for (int h = 0; h < HOOKS && !bad; h++)
        for (uint32_t i = 0; i < w->hooks[h].count && !bad; i++)
            bad = set_slot(w->ops, w->hooks[h].at[i], w->hooks[h].prot[i], w->hooks[h].to) != 0;
    if (!bad && slots_hold(w, 1))
        return 0;
    for (int h = 0; h < HOOKS; h++)
        for (uint32_t i = 0; i < w->hooks[h].count; i++)
            set_slot(w->ops, w->hooks[h].at[i], w->hooks[h].prot[i], w->hooks[h].from);
    return slots_hold(w, 0) ? -1 : -2;
}

static int same_bytes(const ig_ops *o, uint64_t at, const uint8_t *want, size_t bytes)
{
    uint8_t *seen = malloc(bytes);
    int same = seen && o->held_read(o->ctx, at, seen, bytes) == 0 && memcmp(seen, want, bytes) == 0;
    free(seen);
    return same;
}

static size_t page_up(size_t v)
{
    return (v + IG_PAGE - 1) & ~(size_t)(IG_PAGE - 1);
}

static int fill(work *w, const uint8_t *image, const ig_head *head, uint64_t base, size_t total)
{
    const ig_ops *o = w->ops;
    size_t code = page_up(head->code_bytes), data = total - head->data_at;
    uint64_t next = 0;
    uint32_t value = 0;
    if (o->unmap(o->ctx, base - IG_PAGE, IG_PAGE) != 0 || o->unmap(o->ctx, base + code, head->data_at - code) != 0)
        return -1;
    if (o->protection(o->ctx, base - IG_PAGE, IG_PAGE) >= 0 || o->protection(o->ctx, base + code, IG_PAGE) >= 0 ||
        o->protection(o->ctx, base, code) != (PROT_R | PROT_W))
        return -1;
    if (o->held_write(o->ctx, base, image, head->code_bytes) != 0 || !same_bytes(o, base, image, head->code_bytes))
        return -1;
    if (o->protect(o->ctx, base, code, PROT_R | PROT_X) != 0 || o->protection(o->ctx, base, code) != (PROT_R | PROT_X) ||
        o->protection(o->ctx, base + head->data_at, data) != (PROT_R | PROT_W))
        return -1;
    if (o->step(o->ctx, base + head->selftest_at, &next, &value) != 0 || value != IG_SELFTEST ||
        next != base + head->selftest_at + IG_SELFTEST_BYTES)
        return -1;
    if (o->held_write(o->ctx, base + head->shared_at, &w->shared, sizeof(w->shared)) != 0 ||
        !same_bytes(o, base + head->shared_at, (const uint8_t *)&w->shared, sizeof(w->shared)))
        return -1;
    return 0;
}

static int head_ok(const ig_head *h, size_t bytes)
{
    return h->magic == IG_MAGIC && h->abi == IG_ABI && h->code_bytes == bytes && h->data_at % IG_PAGE == 0 &&
           h->data_at >= page_up(h->code_bytes) + IG_PAGE && h->data_end > h->data_at && h->data_end - h->data_at <= (4u << 20) && h->shared_at % 8 == 0 && h->shared_at >= h->data_at &&
           h->shared_at + sizeof(ig_shared) <= h->data_end && h->selftest_at < bytes && h->flip_at < bytes &&
           h->register_at < bytes && h->pad_read_at < bytes && h->pad_state_at < bytes;
}

ig_inject_state ig_inject(const ig_ops *ops, const uint8_t *image, size_t image_bytes, uint64_t tsc_hz, const ig_inbox *inbox, ig_inject_result *out)
{
    work w = {.ops = ops, .out = out};
    ig_head head;
    memset(out, 0, sizeof(*out));
    if (image_bytes < sizeof(head))
        return refuse(&w, IG_WHY_ACCESS, "module");
    memcpy(&head, image, sizeof(head));
    if (!head_ok(&head, image_bytes) || !tsc_hz)
        return refuse(&w, IG_WHY_ACCESS, "module");
    ig_target target;
    if (ops->target(ops->ctx, &target) != 0) {
        refuse(&w, IG_WHY_ACCESS, "eboot.bin");
        return IG_INJECT_LATER;
    }
    if (find_symbols(&w) != 0 || find_slots(&w, &target) != 0)
        return IG_INJECT_LATER;
    if (!ops->allowed(ops->asker)) {
        refuse(&w, IG_WHY_LATE, "");
        return IG_INJECT_LATER;
    }
    out->held = 1;
    int held = ops->hold(ops->ctx);
    if (held != 0) {
        refuse(&w, IG_WHY_ACCESS, "attach");
        return held > 0 ? IG_INJECT_LATER : IG_INJECT_REFUSED;
    }
#ifdef PS5T_INGAME_STAGE
    if (PS5T_INGAME_STAGE != IG_STAGE_HOOKS) {
        int answers = PS5T_INGAME_STAGE == IG_STAGE_STEP ? ops->answers(ops->ctx) : 0;
        ops->release(ops->ctx);
        refuse(&w, IG_WHY_ACCESS, answers == 0 ? "test build, passed" : "test build, getpid");
        return IG_INJECT_TRIED;
    }
#endif
    size_t total = page_up(head.data_end);
    uint64_t base = 0;
    ig_inject_state state = IG_INJECT_REFUSED;
    if (!slots_hold(&w, 0)) {
        refuse(&w, IG_WHY_ACCESS, "import");
        state = IG_INJECT_LATER;
    } else if (ops->answers(ops->ctx) != 0) {
        refuse(&w, IG_WHY_ACCESS, "getpid");
        state = IG_INJECT_LATER;
    } else if (ops->map(ops->ctx, total + IG_PAGE, &base) != 0 || !base || base % IG_PAGE) {
        refuse(&w, IG_WHY_ACCESS, "mmap");
    } else {
        base += IG_PAGE;
        w.shared.magic = IG_MAGIC;
        w.shared.abi = IG_ABI;
        w.shared.bytes = sizeof(ig_shared);
        w.shared.tsc_hz = tsc_hz;
        w.shared.inbox = *inbox;
        w.hooks[HOOK_FLIP].to = base + head.flip_at;
        w.hooks[HOOK_REGISTER].to = base + head.register_at;
        w.hooks[HOOK_PAD_READ].to = base + head.pad_read_at;
        w.hooks[HOOK_PAD_STATE].to = base + head.pad_state_at;
        int wired = -1;
        if (fill(&w, image, &head, base, total) != 0)
            refuse(&w, IG_WHY_ACCESS, "module");
        else if (!ops->ready(ops->ctx))
            refuse(&w, IG_WHY_ACCESS, "time");
        else if ((wired = wire(&w)) != 0)
            refuse(&w, IG_WHY_ACCESS, "import");
        if (wired == 0) {
            state = IG_INJECT_DONE;
            out->base = base;
            out->shared = base + head.shared_at;
        } else if (wired == -1) {
            size_t code = page_up(head.code_bytes);
            ops->unmap(ops->ctx, base, code);
            ops->unmap(ops->ctx, base + head.data_at, total - head.data_at);
        }
    }
    ops->release(ops->ctx);
    return state;
}
