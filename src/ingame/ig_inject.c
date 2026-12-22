#include "ig_inject.h"
#include "ig_stub.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PROT_R 1
#define PROT_W 2
#define PROT_X 4
#define SCAN_BYTES (64u << 10)
#define SCAN_MAX (1ull << 30)
#define DATA_EVERY 10u
#define DATA_MAX (16u << 20)
#define STUB_MARGIN 64u
#define HOLD_TRIES 3
#define WRITE_TRIES 3
#define HOLD_PAUSE_US 5000
#define PASS_US 10000000
#define ARMED_US 30000000
#define UNREAD 0xa5
#define NO_OFFSET ((size_t)-1)

typedef struct {
    const char *library;
    const char *name;
    size_t call_at;
    size_t head_at;
    int optional;
} import;

static const import g_imports[] = {
    [IG_HOOK_FLIP] = {"libSceAgc.sprx", "sceAgcDcbSetFlip", offsetof(ig_calls, flip), offsetof(ig_head, flip_at), 0},
    [IG_HOOK_REGISTER] = {"libSceVideoOut.sprx", "sceVideoOutRegisterBuffers2", offsetof(ig_calls, register_buffers), offsetof(ig_head, register_at), 0},
    [IG_HOOK_PAD_READ] = {"libScePad.sprx", "scePadRead", offsetof(ig_calls, pad_read), offsetof(ig_head, pad_read_at), 0},
    [IG_HOOK_PAD_STATE] = {"libScePad.sprx", "scePadReadState", offsetof(ig_calls, pad_state), offsetof(ig_head, pad_state_at), 0},
    [IG_HOOK_FLIP_RATE] = {"libSceVideoOut.sprx", "sceVideoOutSetFlipRate", offsetof(ig_calls, flip_rate), offsetof(ig_head, flip_rate_at), 1},
    [IG_HOOK_FLIP_PENDING] = {"libSceVideoOut.sprx", "sceVideoOutIsFlipPending", offsetof(ig_calls, flip_pending), offsetof(ig_head, flip_pending_at), 1},
    [IG_HOOK_FLIP_STATUS] = {"libSceVideoOut.sprx", "sceVideoOutGetFlipStatus", offsetof(ig_calls, flip_status), offsetof(ig_head, flip_status_at), 1},
    {"libSceAgc.sprx", "sceAgcCbNop", offsetof(ig_calls, cb_nop), NO_OFFSET, 0},
    {"libkernel.sprx", "sceKernelAllocateDirectMemory", offsetof(ig_calls, alloc_direct), NO_OFFSET, 0},
    {"libkernel.sprx", "sceKernelMapDirectMemory", offsetof(ig_calls, map_direct), NO_OFFSET, 0},
    {"libkernel.sprx", "sceKernelReleaseDirectMemory", offsetof(ig_calls, release_direct), NO_OFFSET, 0},
    {"libkernel.sprx", "sceKernelAvailableDirectMemorySize", offsetof(ig_calls, avail_direct), NO_OFFSET, 0},
    {"libkernel.sprx", "sceKernelGetDirectMemorySize", offsetof(ig_calls, direct_size), NO_OFFSET, 0},
    {"libkernel.sprx", "sceKernelMapFlexibleMemory", offsetof(ig_calls, map_flexible), NO_OFFSET, 1},
};

#define IMPORTS (sizeof(g_imports) / sizeof(g_imports[0]))

static const ig_wish g_helpers[] = {{"libkernel.sprx", "sceKernelMunmap", 0}, {"libkernel.sprx", "sceKernelUsleep", 0}};

static const uint64_t g_places[] = {0x6d40000000ull, 0x8740000000ull, 0xa340000000ull, 0x5940000000ull};
#define PLACES_END 0xfc00000000ull

typedef struct {
    const ig_ops *ops;
    const ig_images *images;
    ig_load *load;
    ig_inject_result *out;
    char said[768];
    size_t said_len;
} work;

static ig_inject_state refuse(work *w, ig_inject_state state, ig_why why, const char *detail)
{
    w->out->why = why;
    snprintf(w->out->detail, sizeof(w->out->detail), "%s", detail);
    return state;
}

__attribute__((format(printf, 2, 3))) static void note(work *w, const char *fmt, ...)
{
    va_list ap;
    size_t room = sizeof(w->said) - w->said_len;
    va_start(ap, fmt);
    int n = vsnprintf(w->said + w->said_len, room, fmt, ap);
    va_end(ap);
    w->said_len += n < 0 ? 0 : (size_t)n < room ? (size_t)n : room - 1;
}

static void tell(work *w)
{
    for (char *at = w->said, *next; w->said_len && at; at = next) {
        next = strstr(at, "; ");
        if (next) {
            *next = 0;
            next += 2;
        }
        if (*at)
            w->ops->say(w->ops->ctx, at);
    }
    w->said_len = 0;
}

static int64_t passed_ms(const work *w)
{
    return (w->ops->now_us(w->ops->ctx) - w->load->armed_us) / 1000;
}

static uint32_t hook_at(const work *w, int h)
{
    uint32_t at;
    memcpy(&at, (const uint8_t *)&w->load->head + g_imports[h].head_at, sizeof(at));
    return at;
}

int ig_inject_wish(ig_load *load, const char *library, const char *name)
{
    for (int i = 0; i < load->wish_count; i++)
        if (strcmp(load->wishes[i].name, name) == 0)
            return i;
    if (load->wish_count == IG_WISHES_MAX)
        return -1;
    load->wishes[load->wish_count] = (ig_wish){library, name, 0};
    return load->wish_count++;
}

static uint64_t address(work *w, const char *library, const char *name)
{
    int i = ig_inject_wish(w->load, library, name);
    return i < 0 ? 0 : w->load->wishes[i].at;
}

static int find_symbols(work *w)
{
    for (size_t i = 0; i < IMPORTS; i++) {
        uint64_t at = address(w, g_imports[i].library, g_imports[i].name);
        if (!at && !g_imports[i].optional) {
            refuse(w, IG_INJECT_LATER, IG_WHY_SYMBOLS, g_imports[i].name);
            return -1;
        }
        memcpy((uint8_t *)&w->load->calls + g_imports[i].call_at, &at, sizeof(at));
        if (i < IG_HOOKS)
            w->load->hooks[i].from = hook_at(w, (int)i) ? at : 0;
    }
    for (size_t i = 0; i < sizeof(g_helpers) / sizeof(g_helpers[0]); i++)
        if (!address(w, g_helpers[i].library, g_helpers[i].name)) {
            refuse(w, IG_INJECT_LATER, IG_WHY_SYMBOLS, g_helpers[i].name);
            return -1;
        }
    return 0;
}

static ig_inject_state survey(work *w)
{
    ig_load *l = w->load;
    const ig_ops *o = w->ops;
    for (size_t i = 0; i < IMPORTS; i++)
        ig_inject_wish(l, g_imports[i].library, g_imports[i].name);
    for (size_t i = 0; i < sizeof(g_helpers) / sizeof(g_helpers[0]); i++)
        ig_inject_wish(l, g_helpers[i].library, g_helpers[i].name);
    int held = o->hold(o->ctx);
    if (held != 0)
        return refuse(w, held > 0 ? IG_INJECT_LATER : IG_INJECT_REFUSED, IG_WHY_ACCESS, "stop");
    int64_t from = o->now_us(o->ctx);
    int rc = o->survey(o->ctx, &l->target, l->wishes, l->wish_count) == 0 && o->ready(o->ctx) ? 0 : -1;
    int64_t took = o->now_us(o->ctx) - from;
    o->release(o->ctx);
    note(w, "module list read in %lld us, answer %d", (long long)took, rc);
    if (rc != 0) {
        tell(w);
        return refuse(w, IG_INJECT_LATER, IG_WHY_ACCESS, "eboot.bin");
    }
    if (find_symbols(w) != 0) {
        note(w, "; %s is not there yet", w->out->detail);
        tell(w);
        return IG_INJECT_LATER;
    }
    const ig_target *t = &l->target;
    note(w, "; code %#llx+%#llx, imports %#llx+%#llx, data %#llx+%#llx", (unsigned long long)t->code, (unsigned long long)t->code_bytes,
         (unsigned long long)t->imports, (unsigned long long)t->imports_bytes, (unsigned long long)t->data, (unsigned long long)t->data_bytes);
    tell(w);
    l->surveyed = 1;
    return IG_INJECT_DONE;
}

static int scan(work *w, uint64_t from, uint64_t bytes, uint64_t *buf)
{
    int too_many = -1;
    if (!from || from % 8 || !bytes || bytes > SCAN_MAX)
        return -2;
    for (uint64_t at = from, end = from + bytes; at < end;) {
        size_t n = end - at < SCAN_BYTES ? (size_t)(end - at) : SCAN_BYTES;
        memset(buf, 0, n);
        if (w->ops->read(w->ops->ctx, at, buf, n) != 0) {
            n = n < IG_PAGE ? n : IG_PAGE;
            memset(buf, 0, n);
            if (w->ops->read(w->ops->ctx, at, buf, n) != 0)
                memset(buf, 0, n);
        }
        for (size_t i = 0; i < n / 8; i++)
            for (int h = 0; buf[i] && h < IG_HOOKS; h++) {
                ig_hook *k = &w->load->hooks[h];
                if (buf[i] != k->from)
                    continue;
                if (k->count == IG_SLOTS_MAX)
                    too_many = h;
                else
                    k->at[k->count++] = at + i * 8;
            }
        at += n;
    }
    return too_many;
}

static int complete(const ig_hook *k)
{
    return k[IG_HOOK_FLIP].count && k[IG_HOOK_REGISTER].count && (k[IG_HOOK_PAD_READ].count || k[IG_HOOK_PAD_STATE].count);
}

static int find_slots(work *w, const ig_target *t)
{
    ig_hook *k = w->load->hooks;
    uint64_t *buf = malloc(SCAN_BYTES);
    if (!buf) {
        refuse(w, IG_INJECT_LATER, IG_WHY_ACCESS, "memory");
        return -1;
    }
    int found = scan(w, t->imports, t->imports_bytes, buf);
    if (found == -1 && !complete(k) && w->load->scans++ % DATA_EVERY == 0)
        found = scan(w, t->data, t->data_bytes, buf);
    free(buf);
    if (found == -2)
        refuse(w, IG_INJECT_LATER, IG_WHY_ACCESS, "eboot.bin");
    else if (found >= 0)
        refuse(w, IG_INJECT_LATER, IG_WHY_SYMBOLS, g_imports[found].name);
    else if (!k[IG_HOOK_FLIP].count || !k[IG_HOOK_REGISTER].count)
        refuse(w, IG_INJECT_LATER, IG_WHY_NO_FLIP, "");
    else if (!complete(k))
        refuse(w, IG_INJECT_LATER, IG_WHY_NO_PAD, "");
    else
        return 0;
    return -1;
}

static int slots_are(work *w, int h, uint64_t value)
{
    const ig_hook *k = &w->load->hooks[h];
    for (uint32_t i = 0; i < k->count; i++) {
        uint64_t v = 0;
        if (w->ops->read(w->ops->ctx, k->at[i], &v, 8) != 0 || v != value)
            return 0;
    }
    return 1;
}

static int set_slots(work *w, int h, uint64_t value)
{
    const ig_hook *k = &w->load->hooks[h];
    int bad = 0;
    for (uint32_t i = 0; i < k->count; i++)
        bad |= w->ops->write(w->ops->ctx, k->at[i], &value, 8) != 0;
    return !bad && slots_are(w, h, value) ? 0 : -1;
}

static int all_original(work *w)
{
    int same = 1;
    for (int h = 0; h < IG_HOOKS; h++)
        same &= slots_are(w, h, w->load->hooks[h].from);
    return same;
}

static int slots_plain(work *w)
{
    for (int h = 0; h < IG_HOOKS; h++)
        for (uint32_t i = 0; i < w->load->hooks[h].count; i++) {
            int prot = w->ops->protection(w->ops->ctx, w->load->hooks[h].at[i], 8);
            if (prot < 0 || prot & PROT_X)
                return 0;
        }
    return 1;
}

static int all_back(work *w)
{
    for (int i = 0; i < WRITE_TRIES; i++) {
        for (int h = 0; h < IG_HOOKS; h++)
            set_slots(w, h, w->load->hooks[h].from);
        if (all_original(w))
            return 0;
    }
    return -1;
}

static int find_room(work *w, const ig_target *t, uint64_t *out)
{
    uint64_t from = t->code + t->code_bytes - IG_PAGE;
    uint8_t *page = malloc(IG_PAGE);
    size_t best = 0, end = 0, used = 0, need = (w->images->stub_bytes + 15) / 16 * 16 + 2 * STUB_MARGIN;
    int prot = w->ops->protection(w->ops->ctx, from, IG_PAGE);
    if (!page || t->code_bytes < IG_PAGE || prot < 0 || !(prot & PROT_X)) {
        note(w, "; the last code page has protection %d", prot);
        free(page);
        refuse(w, IG_INJECT_REFUSED, IG_WHY_ACCESS, "code");
        return -1;
    }
    memset(page, UNREAD, IG_PAGE);
    int rc = w->ops->read(w->ops->ctx, from, page, IG_PAGE);
    for (size_t i = 0, run = 0; rc == 0 && i < IG_PAGE; i++) {
        run = page[i] ? 0 : run + 1;
        used = page[i] ? i + 1 : used;
        if (run > best) {
            best = run;
            end = i + 1;
        }
    }
    free(page);
    note(w, "; last code page %#llx protection %d, read %d, used up to %#zx, longest free run %zu of %zu needed", (unsigned long long)from, prot, rc, used, best,
         need);
    if (rc != 0 || best < need) {
        refuse(w, IG_INJECT_REFUSED, IG_WHY_ACCESS, rc != 0 ? "code" : "no free code space");
        return -1;
    }
    *out = from + (end - need + STUB_MARGIN) / 16 * 16;
    return 0;
}

static uint64_t page_up(uint64_t v)
{
    return (v + IG_PAGE - 1) & ~(uint64_t)(IG_PAGE - 1);
}

static int find_place(work *w)
{
    ig_load *l = w->load;
    l->base = 0;
    l->code_bytes = page_up(l->head.code_bytes);
    l->data_bytes = page_up(l->head.data_end) - l->head.data_at + IG_PAGE;
    for (size_t i = 0; i < sizeof(g_places) / sizeof(g_places[0]) && !l->base; i++) {
        uint64_t at = w->ops->vacant(w->ops->ctx, g_places[i] - IG_PAGE, PLACES_END, l->head.data_at + l->data_bytes + 2 * IG_PAGE);
        l->base = at ? at + IG_PAGE : 0;
    }
    l->gate = l->base + page_up(l->head.data_end);
    note(w, "; place for the module %#llx, %llu KB", (unsigned long long)l->base, (unsigned long long)(l->code_bytes + l->data_bytes) >> 10);
    if (l->base)
        return 0;
    refuse(w, IG_INJECT_REFUSED, IG_WHY_ACCESS, "address space");
    return -1;
}

static uint8_t *make_stub(work *w)
{
    ig_load *l = w->load;
    int pass = l->stage == IG_STAGE_PASS;
    const uint64_t values[IG_STUB_VALUES] = {
        [IG_STUB_ORIGINAL] = l->calls.register_buffers,
        [IG_STUB_ENTER] = l->base + l->head.register_at,
        [IG_STUB_BASE] = l->base,
        [IG_STUB_CODE] = pass ? 0 : l->code_bytes,
        [IG_STUB_DATA_AT] = l->head.data_at,
        [IG_STUB_DATA] = l->data_bytes,
        [IG_STUB_GATE] = l->gate,
        [IG_STUB_TOKEN] = l->token,
        [IG_STUB_ALLOC] = l->calls.alloc_direct,
        [IG_STUB_MAP] = l->calls.map_direct,
        [IG_STUB_UNMAP] = address(w, g_helpers[0].library, g_helpers[0].name),
        [IG_STUB_RELEASE] = l->calls.release_direct,
        [IG_STUB_SIZE] = l->calls.direct_size,
        [IG_STUB_SLEEP] = address(w, g_helpers[1].library, g_helpers[1].name),
        [IG_STUB_FLEX] = l->calls.map_flexible,
    };
    uint8_t *code = malloc(w->images->stub_bytes);
    if (!code) {
        refuse(w, IG_INJECT_LATER, IG_WHY_ACCESS, "memory");
        return NULL;
    }
    memcpy(code, w->images->stub, w->images->stub_bytes);
    for (size_t i = 0; i + 8 <= w->images->stub_bytes; i++) {
        uint64_t mark;
        memcpy(&mark, code + i, 8);
        if (mark - IG_STUB_MARK >= IG_STUB_VALUES)
            continue;
        memcpy(code + i, &values[mark - IG_STUB_MARK], 8);
        i += 7;
    }
    return code;
}

static int head_ok(const ig_head *h, size_t bytes)
{
    return h->magic == IG_MAGIC && h->abi == IG_ABI && h->code_bytes == bytes && h->data_at % IG_PAGE == 0 &&
           h->data_at >= page_up(h->code_bytes) + IG_PAGE && h->data_end > h->data_at && h->data_end - h->data_at <= DATA_MAX && h->shared_at % 8 == 0 &&
           h->shared_at >= h->data_at && h->shared_at + sizeof(ig_shared) <= h->data_end && h->flip_at < bytes && h->register_at < bytes &&
           h->pad_read_at < bytes && h->pad_state_at < bytes && h->flip_rate_at < bytes &&
           h->flip_pending_at < bytes && h->flip_status_at < bytes;
}

static void wipe(work *w, uint64_t at, const uint8_t *blank)
{
    for (int i = 0; i < WRITE_TRIES; i++)
        if (w->ops->write(w->ops->ctx, at, blank, w->images->stub_bytes) == 0)
            return;
}

static ig_inject_state arm_held(work *w, const ig_target *t)
{
    ig_load *l = w->load;
    uint64_t at = 0;
    if (!all_original(w) || !slots_plain(w))
        return refuse(w, IG_INJECT_LATER, IG_WHY_ACCESS, "import");
    if (l->stage == IG_STAGE_STOP)
        return refuse(w, IG_INJECT_TRIED, IG_WHY_ACCESS, "test build, passed");
    if (find_room(w, t, &at) != 0 || find_place(w) != 0)
        return IG_INJECT_REFUSED;
    if (l->stage == IG_STAGE_SPACE)
        return refuse(w, IG_INJECT_TRIED, IG_WHY_ACCESS, "test build, passed");
    uint8_t *code = make_stub(w), *blank = calloc(1, w->images->stub_bytes);
    ig_inject_state state = IG_INJECT_REFUSED;
    if (!code || !blank) {
        state = IG_INJECT_LATER;
        if (code)
            refuse(w, state, IG_WHY_ACCESS, "memory");
    } else if (w->ops->write(w->ops->ctx, at, code, w->images->stub_bytes) != 0) {
        wipe(w, at, blank);
        refuse(w, state, IG_WHY_ACCESS, "code write");
    } else if (!w->ops->ready(w->ops->ctx)) {
        wipe(w, at, blank);
        state = refuse(w, IG_INJECT_LATER, IG_WHY_ACCESS, "time");
    } else if (set_slots(w, IG_HOOK_REGISTER, at) != 0) {
        int back = all_back(w);
        refuse(w, state, IG_WHY_ACCESS, "import");
        note(w, "; the import could not be changed%s", back == 0 ? "" : " and NOT be put back");
    } else {
        l->stub = at;
        l->armed = 1;
        l->armed_us = w->ops->now_us(w->ops->ctx);
        state = IG_INJECT_ARMED;
        note(w, "; %zu bytes at %#llx, the import points there", w->images->stub_bytes, (unsigned long long)at);
    }
    free(code);
    free(blank);
    return state;
}

static ig_inject_state arm(work *w)
{
    ig_load *l = w->load;
    const ig_ops *o = w->ops;
    if (!o->allowed(o->asker))
        return refuse(w, IG_INJECT_LATER, IG_WHY_LATE, "");
    if (!l->surveyed) {
        ig_inject_state state = survey(w);
        w->out->held = state != IG_INJECT_DONE;
        if (state != IG_INJECT_DONE)
            return state;
    }
    for (int h = 0; h < IG_HOOKS; h++)
        l->hooks[h].count = 0;
    int64_t from = o->now_us(o->ctx);
    if (find_slots(w, &l->target) != 0)
        return IG_INJECT_LATER;
    l->token = ((uint64_t)o->now_us(o->ctx) << 16 ^ l->hooks[IG_HOOK_REGISTER].from) | 1;
    note(w, "imports found");
    for (int h = 0; h < IG_HOOKS; h++)
        note(w, " %u", l->hooks[h].count);
    note(w, " in %lld us, first %#llx", (long long)(o->now_us(o->ctx) - from), (unsigned long long)l->hooks[IG_HOOK_REGISTER].at[0]);
    tell(w);
    if (!o->allowed(o->asker))
        return refuse(w, IG_INJECT_LATER, IG_WHY_LATE, "");
    w->out->held = 1;
    int held = o->hold(o->ctx);
    if (held != 0)
        return refuse(w, held > 0 ? IG_INJECT_LATER : IG_INJECT_REFUSED, IG_WHY_ACCESS, "stop");
    ig_inject_state state = arm_held(w, &l->target);
    o->release(o->ctx);
    tell(w);
    return state;
}

static int hold(work *w)
{
    for (int i = 0; i < HOLD_TRIES; i++) {
        if (w->ops->hold(w->ops->ctx) == 0)
            return 0;
        w->ops->nap(w->ops->ctx, HOLD_PAUSE_US);
    }
    return -1;
}

static int claim(work *w, uint32_t value)
{
    int rc = -1;
    for (int i = 0; i < WRITE_TRIES && rc != 0; i++)
        rc = w->ops->write(w->ops->ctx, w->load->gate + offsetof(ig_gate, claim), &value, sizeof(value));
    return rc;
}

static int waits(work *w, ig_gate *g)
{
    return w->ops->read(w->ops->ctx, w->load->gate, g, sizeof(*g)) == 0 && g->token == w->load->token && g->state == IG_GATE_WAITING;
}

static void let_go(work *w)
{
    ig_gate seen;
    for (int i = 0; i < WRITE_TRIES; i++)
        if (waits(w, &seen)) {
            claim(w, IG_CLAIM_LEAVE);
            return;
        }
}

static int fill(work *w, const ig_inbox *inbox)
{
    const ig_load *l = w->load;
    ig_shared shared;
    memset(&shared, 0, sizeof(shared));
    shared.magic = IG_MAGIC;
    shared.abi = IG_ABI;
    shared.bytes = sizeof(shared);
    shared.calls = l->calls;
    shared.tsc_hz = w->images->tsc_hz;
    shared.inbox = *inbox;
    if (w->ops->write(w->ops->ctx, l->base, w->images->module, w->images->module_bytes) != 0 ||
        w->ops->write(w->ops->ctx, l->base + l->head.shared_at, &shared, sizeof(shared)) != 0)
        return -1;
    return 0;
}

static int make_runnable(work *w)
{
    const ig_load *l = w->load;
    const int prot = PROT_R | PROT_W | PROT_X;
    int data = w->ops->protection(w->ops->ctx, l->base + l->head.data_at, l->data_bytes);
    int set = w->ops->protect(w->ops->ctx, l->base, l->code_bytes, prot), now = w->ops->protection(w->ops->ctx, l->base, l->code_bytes);
    note(w, "; module data protection %d, code protection %d, answer %d", data, now, set);
    return data == (PROT_R | PROT_W) && set == 0 && now == prot ? 0 : -1;
}

static ig_inject_state enter(work *w)
{
    ig_load *l = w->load;
    ig_gate seen = {0};
    const char *what = NULL;
    if (!waits(w, &seen))
        what = "slow";
    else if (make_runnable(w) != 0)
        what = "module";
    else if (!w->ops->ready(w->ops->ctx))
        what = "time";
    if (what) {
        let_go(w);
        return refuse(w, IG_INJECT_REFUSED, IG_WHY_ACCESS, what);
    }
    int bad = 0;
    for (int h = 0; h < IG_HOOKS && !bad; h++) {
        ig_hook *k = &l->hooks[h];
        k->to = l->base + hook_at(w, h);
        bad = !slots_are(w, h, h == IG_HOOK_REGISTER ? l->stub : k->from);
    }
    for (int h = 0; h < IG_HOOKS && !bad; h++)
        bad = set_slots(w, h, l->hooks[h].to) != 0;
    if (!bad && claim(w, IG_CLAIM_GO) == 0)
        return IG_INJECT_DONE;
    refuse(w, IG_INJECT_REFUSED, IG_WHY_ACCESS, "import");
    int back = all_back(w);
    claim(w, back == 0 ? IG_CLAIM_LEAVE : IG_CLAIM_GO);
    if (back != 0)
        note(w, "; not every import could be put back, the module stays");
    l->armed = 0;
    return IG_INJECT_REFUSED;
}

static ig_inject_state give_up(work *w, ig_inject_state state)
{
    if (w->load->armed)
        note(w, "; import %s", ig_inject_undo(w->load, w->ops) == 0 ? "put back" : "NOT put back, it passes every call on");
    tell(w);
    return state;
}

static ig_inject_state leave(work *w, ig_inject_state state)
{
    let_go(w);
    return give_up(w, state);
}

static ig_inject_state meet(work *w, const ig_inbox *inbox)
{
    ig_load *l = w->load;
    const ig_ops *o = w->ops;
    ig_gate seen = {0};
    if (!waits(w, &seen)) {
        int64_t age = passed_ms(w);
        if (l->stage == IG_STAGE_PASS && age * 1000 > PASS_US) {
            note(w, "the import pointed at the test code for %lld ms", (long long)age);
            return give_up(w, refuse(w, IG_INJECT_TRIED, IG_WHY_ACCESS, "test build, passed"));
        }
        if (age * 1000 <= ARMED_US)
            return IG_INJECT_ARMED;
        note(w, "no buffers registered in %lld ms", (long long)age);
        return give_up(w, refuse(w, IG_INJECT_REFUSED, IG_WHY_LATE, "buffers"));
    }
    int64_t from = o->now_us(o->ctx);
    note(w, "buffers are being registered %lld ms later, module memory is at %#llx (%s), waited %u", (long long)passed_ms(w), (unsigned long long)l->base, seen.flexible ? "flexible" : "direct", seen.waited);
    if (l->stage == IG_STAGE_MEET) {
        claim(w, IG_CLAIM_LEAVE);
        ig_gate g = {0};
        int gone = 0, read = 0;
        for (int i = 0; i < 20 && !gone; i++) {
            o->nap(o->ctx, HOLD_PAUSE_US);
            memset(&g, 0, sizeof(g));
            read = o->read(o->ctx, l->gate, &g, sizeof(g));
            gone = read != 0 || g.token != l->token;
        }
        note(w, "; read %d, its state %u, claim %u, token %s", read, g.state, g.claim, g.token == l->token ? "ours" : "not ours");
        note(w, "; memory %s", gone ? "given back" : "NOT given back");
        return give_up(w, refuse(w, IG_INJECT_TRIED, IG_WHY_ACCESS, "test build, passed"));
    }
    if (!o->allowed(o->asker))
        return leave(w, refuse(w, IG_INJECT_REFUSED, IG_WHY_LATE, ""));
    if (seen.waited > IG_STUB_ALONE / 2 || claim(w, IG_CLAIM_TAKEN) != 0 || !waits(w, &seen))
        return leave(w, refuse(w, IG_INJECT_REFUSED, IG_WHY_ACCESS, "slow"));
    if (fill(w, inbox) != 0)
        return leave(w, refuse(w, IG_INJECT_REFUSED, IG_WHY_ACCESS, "module"));
    note(w, "; filled in %lld us", (long long)(o->now_us(o->ctx) - from));
    if (hold(w) != 0)
        return leave(w, refuse(w, IG_INJECT_REFUSED, IG_WHY_ACCESS, "stop"));
    ig_inject_state state = enter(w);
    if (state != IG_INJECT_DONE) {
        o->release(o->ctx);
        return give_up(w, state);
    }
    o->release(o->ctx);
    l->armed = 0;
    w->out->base = l->base;
    w->out->shared = l->base + l->head.shared_at;
    note(w, "; in after %lld us", (long long)(o->now_us(o->ctx) - from));
    tell(w);
    return IG_INJECT_DONE;
}

ig_inject_state ig_inject(ig_load *load, const ig_ops *ops, const ig_images *images, const ig_inbox *inbox, ig_inject_result *out)
{
    work w = {.ops = ops, .images = images, .load = load, .out = out};
    memset(out, 0, sizeof(*out));
    if (load->armed)
        return meet(&w, inbox);
    if (images->module_bytes < sizeof(load->head) || !images->stub_bytes || images->stub_bytes > IG_STUB_MAX)
        return refuse(&w, IG_INJECT_REFUSED, IG_WHY_ACCESS, "module");
    memcpy(&load->head, images->module, sizeof(load->head));
    if (!head_ok(&load->head, images->module_bytes) || !images->tsc_hz)
        return refuse(&w, IG_INJECT_REFUSED, IG_WHY_ACCESS, "module");
    return arm(&w);
}

int ig_inject_undo(ig_load *load, const ig_ops *ops)
{
    work w = {.ops = ops, .load = load};
    int rc = load->armed ? -1 : 0;
    for (int i = 0; i < WRITE_TRIES && rc != 0 && hold(&w) == 0; i++) {
        if (slots_are(&w, IG_HOOK_REGISTER, load->stub))
            set_slots(&w, IG_HOOK_REGISTER, load->hooks[IG_HOOK_REGISTER].from);
        rc = slots_are(&w, IG_HOOK_REGISTER, load->hooks[IG_HOOK_REGISTER].from) ? 0 : -1;
        ops->release(ops->ctx);
    }
    load->armed = 0;
    return rc;
}
