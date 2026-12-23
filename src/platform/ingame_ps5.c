#include "ingame.h"
#include "kernel_lock.h"
#include "platform.h"
#include "../ingame/ig_kernel.h"
#include "../core/log.h"
#include "../core/util.h"

#include <ps5/kernel.h>
#include <ps5/mdbg.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/user.h>
#include <time.h>
#include <unistd.h>

#define GAME_PROCESS "eboot.bin"
#define PROCESS_BYTES_MAX 4096
#define THREADS_MAX 3072
#define CORES 8
#define USAGE_PAUSE_MS 5000
#define SMALL_PAGE 0x1000u
#define ENTRY_PROT 0x64
#define ENTRIES_MAX 16
#define LOOK_US 1000
#define STOP_SEEN 3
#define STOP_WAIT_US 200000
#define HOLD_US 150000
#define CONT_TRIES 20

enum { SECTION_CODE, SECTION_CONSTANTS, SECTION_IMPORTS, SECTION_DATA };

extern unsigned long KERNEL_OFFSET_VMSPACE_P_ROOT;
extern unsigned long KERNEL_ADDRESS_DMAP_BASE;
char *nid_encode(const char *name, char out[12]);
int sceKernelGetAppInfo(int pid, void *info);
uint64_t sceKernelGetTscFrequency(void);

static int process(int pid, struct kinfo_proc *out)
{
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, pid};
    union {
        struct kinfo_proc p;
        uint8_t bytes[PROCESS_BYTES_MAX];
    } record;
    size_t len = sizeof(record);
    memset(&record, 0, sizeof(record));
    if (sysctl(mib, 4, &record, &len, NULL, 0) != 0 || len < offsetof(struct kinfo_proc, ki_comm) + sizeof(out->ki_comm))
        return -1;
    *out = record.p;
    return out->ki_pid != pid || out->ki_stat == SZOMB || out->ki_flag & P_WEXIT ? -1 : 0;
}

static int64_t started_ms(const struct kinfo_proc *p)
{
    return (int64_t)p->ki_start.tv_sec * 1000 + p->ki_start.tv_usec / 1000;
}

static int runs_title(int pid, const char *title_id)
{
    char info[256];
    size_t n = strlen(title_id);
    memset(info, 0, sizeof(info));
    if (sceKernelGetAppInfo(pid, info) != 0)
        return 0;
    for (size_t i = 0; i + n <= sizeof(info); i++)
        if (memcmp(info + i, title_id, n) == 0)
            return 1;
    return 0;
}

int plat_game_find(const char *title_id, plat_game *out)
{
    plat_proc *procs = malloc(512 * sizeof(*procs));
    int found = 0;
    int n = procs ? plat_proc_list(procs, 512) : 0;
    for (int i = 0; i < n; i++) {
        struct kinfo_proc p;
        if (strcmp(procs[i].name, GAME_PROCESS) != 0 || !runs_title(procs[i].pid, title_id) || process(procs[i].pid, &p) != 0)
            continue;
        out->pid = procs[i].pid;
        out->started = started_ms(&p);
        found++;
    }
    free(procs);
    return found == 1 ? 0 : -1;
}

int plat_game_alive(const plat_game *g)
{
    struct kinfo_proc p;
    return process(g->pid, &p) == 0 && started_ms(&p) == g->started && strcmp(p.ki_comm, GAME_PROCESS) == 0;
}

int plat_game_halted(const plat_game *g)
{
    struct kinfo_proc p;
    return process(g->pid, &p) != 0 || started_ms(&p) != g->started || p.ki_stat == SSTOP || p.ki_stat == SZOMB || (p.ki_flag & P_WEXIT);
}

int64_t plat_game_age_ms(const plat_game *g)
{
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000 - g->started;
}

static int from_kernel(void *ctx, uint64_t at, void *buf, size_t bytes)
{
    (void)ctx;
    plat_kernel_lock();
    int rc = kernel_copyout((intptr_t)at, buf, bytes);
    plat_kernel_unlock();
    return rc == 0 ? 0 : -1;
}

static ig_kernel kernel(void)
{
    return (ig_kernel){NULL, from_kernel, (uint64_t)KERNEL_OFFSET_PROC_P_PID, (uint64_t)KERNEL_OFFSET_PROC_P_VMSPACE,
                       (uint64_t)KERNEL_OFFSET_VMSPACE_P_ROOT, (uint64_t)KERNEL_OFFSET_VMSPACE_VM_PMAP};
}

static volatile int g_held_pid;
static uint64_t g_held_proc;
static int64_t g_held_us;
static char g_held_how[128];
static int g_by_page;

static const int g_fatal[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGSYS, SIGTRAP};
#define FATALS (sizeof(g_fatal) / sizeof(g_fatal[0]))
static struct sigaction g_before[FATALS];

static void let_go_and_die(int sig)
{
    if (g_held_pid > 0)
        kill(g_held_pid, SIGCONT);
    for (size_t i = 0; i < FATALS; i++)
        if (g_fatal[i] == sig)
            sigaction(sig, &g_before[i], NULL);
    raise(sig);
}

static void guard(int on)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = let_go_and_die;
    sigemptyset(&sa.sa_mask);
    for (size_t i = 0; i < FATALS; i++)
        sigaction(g_fatal[i], on ? &sa : &g_before[i], on ? &g_before[i] : NULL);
}

static int64_t game_now(void *ctx)
{
    struct timespec ts;
    (void)ctx;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static void game_nap(void *ctx, int us)
{
    (void)ctx;
    usleep((useconds_t)us);
}

static int same_process(const plat_game *g, struct kinfo_proc *p)
{
    return process(g->pid, p) == 0 && started_ms(p) == g->started && strcmp(p->ki_comm, GAME_PROCESS) == 0;
}

static uint64_t proc_of(const plat_game *g)
{
    const ig_kernel k = kernel();
    struct kinfo_proc p;
    uint64_t at = 0;
    if (g_held_pid == g->pid && g_held_proc)
        return same_process(g, &p) ? g_held_proc : 0;
    if (!same_process(g, &p) || ig_kernel_proc(&k, (uint64_t)KERNEL_ADDRESS_ALLPROC, g->pid, &at) != 0 || !same_process(g, &p))
        return 0;
    return at;
}

static int let_run(const plat_game *g)
{
    struct kinfo_proc p;
    for (int i = 0; i < CONT_TRIES; i++) {
        if (!same_process(g, &p) || kill(g->pid, SIGCONT) != 0)
            return 0;
        usleep(LOOK_US);
        if (!same_process(g, &p) || p.ki_stat != SSTOP)
            return 0;
    }
    return -1;
}

static int game_hold(void *ctx)
{
    const plat_game *g = ctx;
    struct kinfo_proc p, q;
    if (!same_process(g, &p))
        return -1;
    if (p.ki_stat == SSTOP)
        return 1;
    q = p;
    guard(1);
    g_by_page = 0;
    g_held_us = game_now(ctx);
    g_held_pid = g->pid;
    int seen = 0, looks = 0, alive = kill(g->pid, SIGSTOP) == 0;
    while (alive && seen < STOP_SEEN && game_now(ctx) - g_held_us < STOP_WAIT_US) {
        usleep(LOOK_US);
        looks++;
        alive = same_process(g, &q);
        seen = alive && q.ki_stat == SSTOP ? seen + 1 : 0;
    }
    int64_t took = game_now(ctx) - g_held_us;
    uint64_t proc = seen == STOP_SEEN ? proc_of(g) : 0;
    if (proc) {
        g_held_proc = proc;
        snprintf(g_held_how, sizeof(g_held_how), "stopped in %lld us after %d looks, %d threads, was state %d \"%.8s\"", (long long)took, looks,
                 q.ki_numthreads, p.ki_stat, p.ki_wmesg);
        return 0;
    }
    g_held_pid = 0;
    int back = let_run(g);
    guard(0);
    log_msg("ingame: pid %d %s in %lld us, state %d%s", g->pid, seen == STOP_SEEN ? "has no process record" : "did not stop", (long long)took, q.ki_stat, back == 0 ? "" : ", NOT let go");
    return alive ? 1 : -1;
}

static int held(int pid)
{
    struct kinfo_proc p;
    return g_held_pid == pid && process(pid, &p) == 0 && p.ki_stat == SSTOP;
}

static int game_ready(void *ctx)
{
    const plat_game *g = ctx;
    return held(g->pid) && plat_game_alive(g) && game_now(ctx) - g_held_us < HOLD_US;
}

static void game_release(void *ctx)
{
    const plat_game *g = ctx;
    int still = held(g->pid), rc = let_run(g);
    long long us = (long long)(game_now(ctx) - g_held_us);
    g_held_pid = 0;
    g_held_proc = 0;
    guard(0);
    log_msg("ingame: pid %d %s, let go after %lld us%s%s, %d pieces through the page tables", g->pid, g_held_how, us, still ? "" : ", it was not stopped any more",
            rc == 0 ? "" : ", NOT running again", g_by_page);
}

int plat_game_wake(const plat_game *g)
{
    struct kinfo_proc p;
    if (!same_process(g, &p) || p.ki_stat != SSTOP)
        return 0;
    log_msg("ingame: pid %d was still stopped", g->pid);
    return let_run(g);
}

void plat_game_pulse(const plat_game *g, char *out, size_t cap)
{
    struct kinfo_proc p;
    if (same_process(g, &p))
        snprintf(out, cap, "%d threads, state %d \"%.8s\", %llu MB", p.ki_numthreads, p.ki_stat, p.ki_wmesg, (unsigned long long)p.ki_rssize >> 6);
    else
        snprintf(out, cap, "gone");
}

static int through_pages(const plat_game *g, uint64_t at, void *buf, size_t bytes, int to_game)
{
    const ig_kernel k = kernel();
    ig_pages pages;
    uint8_t *p = buf;
    uint64_t proc = proc_of(g);
    if (!proc || ig_kernel_pages(&k, proc, &pages) != 0 || pages.tables != (KERNEL_ADDRESS_DMAP_BASE & ~(SMALL_PAGE - 1ull)))
        return -1;
    while (bytes) {
        uint64_t kaddr;
        size_t room, n = SMALL_PAGE - (size_t)(at % SMALL_PAGE);
        n = n < bytes ? n : bytes;
        if (ig_kernel_translate(&k, &pages, at, &kaddr, &room) != 0 || room < n || !plat_game_alive(g))
            return -1;
        plat_kernel_lock();
        int rc = to_game ? kernel_copyin(p, (intptr_t)kaddr, n) : kernel_copyout((intptr_t)kaddr, p, n);
        plat_kernel_unlock();
        if (rc != 0)
            return -1;
        g_by_page++;
        at += n;
        p += n;
        bytes -= n;
    }
    return 0;
}

static int game_read(void *ctx, uint64_t at, void *buf, size_t bytes)
{
    int pid = ((plat_game *)ctx)->pid;
    plat_kernel_lock();
    int rc = mdbg_copyout(pid, (intptr_t)at, buf, bytes);
    plat_kernel_unlock();
    return rc == 0 || (held(pid) && through_pages(ctx, at, buf, bytes, 0) == 0) ? 0 : -1;
}

static int reads_back(const plat_game *g, uint64_t at, const uint8_t *want, size_t bytes)
{
    uint8_t seen[SMALL_PAGE];
    for (size_t done = 0; done < bytes;) {
        size_t n = bytes - done < sizeof(seen) ? bytes - done : sizeof(seen);
        for (size_t i = 0; i < n; i++)
            seen[i] = (uint8_t)~want[done + i];
        if (game_read((void *)(uintptr_t)g, at + done, seen, n) != 0 || memcmp(seen, want + done, n) != 0)
            return 0;
        done += n;
    }
    return 1;
}

int plat_game_write(const plat_game *g, uint64_t at, const void *buf, size_t bytes)
{
    if (!plat_game_alive(g))
        return -1;
    plat_kernel_lock();
    int rc = mdbg_copyin(g->pid, buf, (intptr_t)at, bytes);
    plat_kernel_unlock();
    if (rc == 0 && reads_back(g, at, buf, bytes))
        return 0;
    return through_pages(g, at, (void *)(uintptr_t)buf, bytes, 1) == 0 && reads_back(g, at, buf, bytes) ? 0 : -1;
}

static int game_write(void *ctx, uint64_t at, const void *buf, size_t bytes)
{
    return plat_game_write(ctx, at, buf, bytes);
}

static int game_survey(void *ctx, ig_target *out, ig_wish *wishes, int count)
{
    const ig_kernel k = kernel();
    ig_section list[IG_SECTIONS];
    ig_symbol symbols[IG_WISHES_MAX];
    uint64_t proc = proc_of(ctx);
    if (!proc || !game_ready(ctx) || count > IG_WISHES_MAX)
        return -1;
    for (int i = 0; i < count; i++) {
        symbols[i].library = wishes[i].library;
        nid_encode(wishes[i].name, symbols[i].nid);
    }
    if (ig_kernel_survey(&k, proc, list, symbols, count) != 0 || !plat_game_alive(ctx))
        return -1;
    for (int i = 0; i < count; i++)
        wishes[i].at = symbols[i].at;
    *out = (ig_target){list[SECTION_CODE].start, list[SECTION_CODE].bytes, list[SECTION_IMPORTS].start, list[SECTION_IMPORTS].bytes & ~7ull,
                       list[SECTION_DATA].start, list[SECTION_DATA].bytes & ~7ull};
    return 0;
}

static uint64_t in_library(int pid, const char *library, const char *name)
{
    uint32_t handle = 0;
    plat_kernel_lock();
    intptr_t at = kernel_dynlib_handle(pid, library, &handle) == 0 ? kernel_dynlib_dlsym(pid, handle, name) : 0;
    plat_kernel_unlock();
    return (uint64_t)at;
}

static int game_protection(void *ctx, uint64_t at, size_t bytes)
{
    const ig_kernel k = kernel();
    uint64_t proc = game_ready(ctx) ? proc_of(ctx) : 0, end = at + bytes;
    int prot = -1;
    for (int i = 0; proc && at < end; i++) {
        ig_entry e;
        if (i == ENTRIES_MAX || ig_kernel_entry(&k, proc, at, 1, &e) != 1 || (prot >= 0 && e.prot != prot))
            return -1;
        prot = e.prot;
        at = e.end;
    }
    return prot;
}

static uint64_t game_vacant(void *ctx, uint64_t from, uint64_t limit, size_t bytes)
{
    const ig_kernel k = kernel();
    uint64_t proc = game_ready(ctx) ? proc_of(ctx) : 0;
    return proc ? ig_kernel_gap(&k, proc, from, limit, bytes) : 0;
}

static int game_protect(void *ctx, uint64_t at, size_t bytes, int prot)
{
    const ig_kernel k = kernel();
    const uint8_t value = (uint8_t)prot;
    ig_entry e;
    uint64_t proc = game_ready(ctx) ? proc_of(ctx) : 0;
    if (!proc || ig_kernel_entry(&k, proc, at, bytes, &e) != 1 || e.start != at || e.end != at + bytes)
        return -1;
    plat_kernel_lock();
    int rc = kernel_copyin(&value, (intptr_t)(e.entry + ENTRY_PROT), sizeof(value));
    plat_kernel_unlock();
    return rc == 0 ? 0 : -1;
}

static void game_say(void *ctx, const char *text)
{
    log_msg("ingame: pid %d %s", ((plat_game *)ctx)->pid, text);
}

void plat_game_ops(plat_game *g, ig_ops *out)
{
    *out = (ig_ops){
        .ctx = g,
        .survey = game_survey,
        .read = game_read,
        .write = game_write,
        .hold = game_hold,
        .ready = game_ready,
        .release = game_release,
        .protection = game_protection,
        .vacant = game_vacant,
        .protect = game_protect,
        .now_us = game_now,
        .nap = game_nap,
        .say = game_say,
    };
}

uint64_t plat_tsc_hz(void)
{
    return sceKernelGetTscFrequency();
}

typedef struct {
    int64_t sec;
    int64_t nsec;
} usage_time;

typedef struct {
    int32_t lo_data;
    uint32_t tid;
    usage_time user;
    usage_time sys;
} usage_entry;

_Static_assert(sizeof(usage_entry) == 0x28, "CPU usage entry size");

static struct {
    int ready;
    int (*cpu_temp)(int *);
    int (*soc_temp)(int, int *);
    int (*fan_duty)(uint16_t *, uint64_t *);
    int (*cpu_usage)(usage_entry *, int32_t *);
    int (*thread_name)(uint32_t, char *);
    int (*soc_clock)(uint32_t *);
    int (*soc_power)(uint32_t *);
    uint32_t idle_tid[CORES];
    int64_t idle_us[CORES];
    int64_t at_ms;
    usage_entry threads[THREADS_MAX];
} g_sense;

static uint64_t own_symbol(const char *name)
{
    static const char *const libraries[] = {"libkernel_sys.sprx", "libkernel.sprx", "libkernel_web.sprx"};
    uint64_t at = 0;
    for (size_t i = 0; i < sizeof(libraries) / sizeof(libraries[0]) && !at; i++)
        at = in_library(getpid(), libraries[i], name);
    return at;
}

static void sensors_find(void)
{
    g_sense.cpu_temp = (int (*)(int *))own_symbol("sceKernelGetCpuTemperature");
    g_sense.soc_temp = (int (*)(int, int *))own_symbol("sceKernelGetSocSensorTemperature");
    g_sense.fan_duty = (int (*)(uint16_t *, uint64_t *))own_symbol("sceKernelGetCurrentFanDuty");
    g_sense.cpu_usage = (int (*)(usage_entry *, int32_t *))own_symbol("sceKernelGetCpuUsage");
    g_sense.thread_name = (int (*)(uint32_t, char *))own_symbol("sceKernelGetThreadName");
    g_sense.soc_clock = (int (*)(uint32_t *))own_symbol("sceKernelGetSocClock");
    g_sense.soc_power = (int (*)(uint32_t *))own_symbol("sceKernelGetSocPowerConsumption");
    g_sense.ready = 1;
}

static int cpu_load(void)
{
    int32_t n = THREADS_MAX;
    if (!g_sense.cpu_usage || !g_sense.thread_name || g_sense.cpu_usage(g_sense.threads, &n) != 0 || n <= 0)
        return -1;
    n = n > THREADS_MAX ? THREADS_MAX : n;
    int64_t now = now_mono_ms(), span = now - g_sense.at_ms, busy = 0;
    int cores = 0;
    for (int core = 0; core < CORES; core++) {
        const usage_entry *t = NULL;
        for (int i = 0; i < n && !t && g_sense.idle_tid[core]; i++)
            if (g_sense.threads[i].tid == g_sense.idle_tid[core])
                t = &g_sense.threads[i];
        int64_t before = t ? g_sense.idle_us[core] : -1;
        for (int i = 0; i < n && !t; i++) {
            char name[64] = {0}, want[16];
            snprintf(want, sizeof(want), "SceIdleCpu%d", core);
            if (g_sense.thread_name(g_sense.threads[i].tid, name) == 0 && strcmp(name, want) == 0)
                t = &g_sense.threads[i];
        }
        g_sense.idle_tid[core] = t ? t->tid : 0;
        if (!t)
            continue;
        g_sense.idle_us[core] = (t->user.sec + t->sys.sec) * 1000000 + (t->user.nsec + t->sys.nsec) / 1000;
        if (before < 0 || span < 200 || span > USAGE_PAUSE_MS)
            continue;
        int64_t idle = (g_sense.idle_us[core] - before) / (span * 10);
        busy += 100 - (idle < 0 ? 0 : idle > 100 ? 100 : idle);
        cores++;
    }
    g_sense.at_ms = now;
    return cores ? (int)((busy + cores / 2) / cores) : -1;
}

void plat_sensors(ig_sensors *out)
{
    int v = 0;
    uint16_t duty = 0;
    uint64_t chassis = 0;
    uint32_t clock[32] = {0}, lane[28] = {0};
    if (!g_sense.ready)
        sensors_find();
    *out = (ig_sensors){-1, -1, -1, -1, -1, -1};
    if (g_sense.cpu_temp && g_sense.cpu_temp(&v) == 0 && v > 0 && v < 150)
        out->cpu_c = v;
    if (g_sense.soc_temp && g_sense.soc_temp(0, &v) == 0 && v > 0 && v < 150)
        out->soc_c = v;
    if (g_sense.fan_duty && g_sense.fan_duty(&duty, &chassis) == 0 && duty <= 1024)
        out->fan_pct = (int32_t)((duty * 100u + 512u) / 1024u);
    if (g_sense.soc_clock && g_sense.soc_clock(clock) == 0 && clock[20] >= 100 && clock[20] <= 5000)
        out->gpu_mhz = (int32_t)clock[20];
    if (g_sense.soc_power && g_sense.soc_power(lane) == 0) {
        uint64_t mw = 0;
        for (int i = 0; i < 8; i++)
            mw += lane[i * 3];
        if (mw > 0 && mw < 1000000)
            out->power_w = (int32_t)(mw / 1000);
    }
    out->cpu_pct = cpu_load();
}
