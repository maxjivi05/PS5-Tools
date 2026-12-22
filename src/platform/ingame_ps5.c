#include "ingame.h"
#include "kernel_lock.h"
#include "platform.h"
#include "../core/log.h"
#include "../core/util.h"
#include "../ingame/ig_trace.h"

#include <errno.h>
#include <machine/reg.h>
#include <ps5/kernel.h>
#include <ps5/mdbg.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define GAME_PROCESS "eboot.bin"
#define TRACE_AUTHID 0x4800000000010003ull
#define GETPID_NID "HoLVWNanBBc"
#define SYSCALL_AT 0xa
#define MODULE_IS_GAME 0u
#define PROCS_MAX 4096
#define PROCESS_BYTES_MAX 4096
#define THREADS_MAX 3072
#define CORES 8
#define PROCESS_RUNS 2
#define CALM_WAIT_MS 3000
#define CALM_LOOK_US 1000
#define USAGE_PAUSE_MS 5000

typedef struct {
    uint64_t next;
    uint64_t path;
    uint64_t unknown0[2];
    uint32_t refcount;
    uint64_t handle;
    uint64_t mapbase;
    uint64_t mapsize;
    uint64_t sections;
    uint64_t section_count;
    uint64_t rest[63];
} game_object;

typedef struct {
    uint64_t owner;
    uint64_t start;
    uint64_t bytes;
} game_section;

enum { SECTION_CODE, SECTION_CONSTANTS, SECTION_IMPORTS, SECTION_DATA, SECTIONS };

int kernel_dynlib_obj(int pid, unsigned int handle, void *obj);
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

int64_t plat_game_age_ms(const plat_game *g)
{
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000 - g->started;
}

static int record_fresh(int pid)
{
    int found = 0;
    plat_kernel_lock();
    intptr_t known = kernel_get_proc(pid);
    intptr_t at = (intptr_t)kernel_getlong((intptr_t)KERNEL_ADDRESS_ALLPROC);
    for (int i = 0; at && i < PROCS_MAX && !found; i++) {
        found = (int)kernel_getint(at + (intptr_t)KERNEL_OFFSET_PROC_P_PID) == pid;
        if (!found)
            at = (intptr_t)kernel_getlong(at);
    }
    plat_kernel_unlock();
    return found && at == known;
}

static int trace(int request, int pid, void *addr, int data)
{
    int self = getpid(), e = EPERM, rc = -1;
    uint8_t caps[16], all[16];
    memset(all, 0xff, sizeof(all));
    plat_kernel_lock();
    uint64_t authid = kernel_get_ucred_authid(self);
    if (authid && kernel_get_ucred_caps(self, caps) == 0 && kernel_set_ucred_authid(self, TRACE_AUTHID) == 0) {
        if (kernel_set_ucred_caps(self, all) == 0) {
            errno = 0;
            rc = (int)syscall(SYS_ptrace, request, pid, addr, data);
            e = errno;
        }
        int back = kernel_set_ucred_caps(self, caps);
        if (kernel_set_ucred_authid(self, authid) != 0 || back != 0)
            log_msg("ingame: could not put the credentials back");
    }
    plat_kernel_unlock();
    errno = e;
    return rc;
}

static int trace_attach(void *ctx)
{
    const plat_game *g = ctx;
    return plat_game_alive(g) && record_fresh(g->pid) ? trace(PT_ATTACH, g->pid, NULL, 0) : -1;
}

static int trace_detach(void *ctx, int sig)
{
    if (trace(PT_DETACH, ((plat_game *)ctx)->pid, (void *)1, sig) == 0)
        return 0;
    return errno == ESRCH ? IG_TRACE_GONE : -1;
}

static int trace_wait(void *ctx, int *sig)
{
    int pid = ((plat_game *)ctx)->pid, status = 0, got = waitpid(pid, &status, WNOHANG);
    if (got == 0 || (got < 0 && errno == EINTR))
        return 0;
    if (got != pid || !WIFSTOPPED(status))
        return -1;
    *sig = WSTOPSIG(status);
    return 1;
}

static int trace_info(void *ctx, int lwp, ig_stop_info *out)
{
    struct ptrace_lwpinfo info;
    memset(&info, 0, sizeof(info));
    if (trace(PT_LWPINFO, lwp ? lwp : ((plat_game *)ctx)->pid, &info, sizeof(info)) != 0)
        return -1;
    out->lwp = (int)info.pl_lwpid;
    out->trap_waits = sigismember(&info.pl_siglist, SIGTRAP) == 1;
    return 0;
}

static int trace_threads(void *ctx, int *list, int max)
{
    return trace(PT_GETLWPLIST, ((plat_game *)ctx)->pid, list, max);
}

static int trace_freeze(void *ctx, int lwp, int frozen)
{
    (void)ctx;
    return trace(frozen ? PT_SUSPEND : PT_RESUME, lwp, NULL, 0);
}

static int trace_resume(void *ctx, int lwp, int step)
{
    return trace(step ? PT_STEP : PT_CONTINUE, lwp ? lwp : ((plat_game *)ctx)->pid, (void *)1, 0);
}

static int trace_clear_step(void *ctx, int lwp)
{
    (void)ctx;
    return trace(PT_CLEARSTEP, lwp, NULL, 0);
}

_Static_assert(sizeof(struct reg) <= sizeof(((ig_regs *)0)->full), "register block size");

static int trace_get_regs(void *ctx, int lwp, ig_regs *out)
{
    struct reg r;
    (void)ctx;
    if (trace(PT_GETREGS, lwp, &r, 0) != 0)
        return -1;
    memcpy(out->full, &r, sizeof(r));
    out->rip = (uint64_t)r.r_rip;
    out->rflags = (uint64_t)r.r_rflags;
    out->rax = (uint64_t)r.r_rax;
    out->rdi = (uint64_t)r.r_rdi;
    out->rsi = (uint64_t)r.r_rsi;
    out->rdx = (uint64_t)r.r_rdx;
    out->r10 = (uint64_t)r.r_r10;
    out->r8 = (uint64_t)r.r_r8;
    out->r9 = (uint64_t)r.r_r9;
    return 0;
}

static int trace_set_regs(void *ctx, int lwp, const ig_regs *in)
{
    struct reg r;
    (void)ctx;
    memcpy(&r, in->full, sizeof(r));
    r.r_rip = (register_t)in->rip;
    r.r_rflags = (register_t)in->rflags;
    r.r_rax = (register_t)in->rax;
    r.r_rdi = (register_t)in->rdi;
    r.r_rsi = (register_t)in->rsi;
    r.r_rdx = (register_t)in->rdx;
    r.r_r10 = (register_t)in->r10;
    r.r_r8 = (register_t)in->r8;
    r.r_r9 = (register_t)in->r9;
    return trace(PT_SETREGS, lwp, &r, 0);
}

static int trace_signal(void *ctx, int lwp, int sig)
{
    int pid = ((plat_game *)ctx)->pid;
    return lwp ? (int)syscall(SYS_thr_kill2, pid, (long)lwp, sig) : kill(pid, sig);
}

static int transfer(int pid, int op, uint64_t at, void *buf, size_t bytes)
{
    struct ptrace_io_desc io = {.piod_op = op, .piod_offs = (void *)at, .piod_addr = buf, .piod_len = bytes};
    return trace(PT_IO, pid, &io, 0) == 0 && io.piod_len == bytes ? 0 : -1;
}

static int game_held_read(void *ctx, uint64_t at, void *buf, size_t bytes)
{
    return transfer(((plat_game *)ctx)->pid, PIOD_READ_D, at, buf, bytes);
}

static game_section g_code;

static int trace_in_game(void *ctx, uint64_t at)
{
    (void)ctx;
    return at >= g_code.start && at - g_code.start < g_code.bytes;
}

static int64_t trace_now(void *ctx)
{
    struct timespec ts;
    (void)ctx;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static void trace_nap(void *ctx, int us)
{
    (void)ctx;
    usleep((useconds_t)us);
}

static ig_trace g_trace;
static uint64_t g_syscall_at;

static int busy_with_itself(const plat_game *g)
{
    struct kinfo_proc p;
    for (int64_t until = now_mono_ms() + CALM_WAIT_MS; now_mono_ms() < until; usleep(CALM_LOOK_US)) {
        if (process(g->pid, &p) != 0 || started_ms(&p) != g->started)
            return 0;
        if (p.ki_numthreads > CORES && p.ki_stat == PROCESS_RUNS)
            return 1;
    }
    return 0;
}

static int game_hold(void *ctx)
{
    if (g_trace.attached && ig_trace_release(&g_trace) == -1)
        return -1;
    uint32_t handle = 0;
    int pid = ((plat_game *)ctx)->pid;
    plat_kernel_lock();
    intptr_t at = kernel_dynlib_handle(pid, "libkernel.sprx", &handle) == 0 ? kernel_dynlib_resolve(pid, handle, GETPID_NID) : 0;
    plat_kernel_unlock();
    g_syscall_at = at ? (uint64_t)at + SYSCALL_AT : 0;
    if (!busy_with_itself(ctx))
        return 1;
    g_trace.o = (ig_trace_ops){
        .ctx = ctx,
        .attach = trace_attach,
        .detach = trace_detach,
        .wait = trace_wait,
        .info = trace_info,
        .threads = trace_threads,
        .freeze = trace_freeze,
        .resume = trace_resume,
        .clear_step = trace_clear_step,
        .get_regs = trace_get_regs,
        .set_regs = trace_set_regs,
        .signal = trace_signal,
        .in_game = trace_in_game,
        .now_us = trace_now,
        .nap = trace_nap,
    };
    int rc = ig_trace_hold(&g_trace);
    if (rc != 0)
        log_msg("ingame: pid %d could not be held (%d threads, %lld us, answer %d)", pid, g_trace.count, (long long)g_trace.held_us, rc);
    return rc;
}

static void game_release(void *ctx)
{
    int rc = ig_trace_release(&g_trace);
    log_msg("ingame: pid %d was held for %lld us, longest %lld us, %d signals lost%s", ((plat_game *)ctx)->pid, (long long)g_trace.held_us,
            (long long)g_trace.longest_us, g_trace.lost, rc == 0 ? "" : rc == IG_TRACE_GONE ? ", it ended" : ", NOT let go");
}

static int game_ready(void *ctx)
{
    (void)ctx;
    return ig_trace_fresh(&g_trace);
}

static int game_held_write(void *ctx, uint64_t at, const void *buf, size_t bytes)
{
    return transfer(((plat_game *)ctx)->pid, PIOD_WRITE_D, at, (void *)(uintptr_t)buf, bytes);
}

static int game_read(void *ctx, uint64_t at, void *buf, size_t bytes)
{
    plat_kernel_lock();
    int rc = mdbg_copyout(((plat_game *)ctx)->pid, (intptr_t)at, buf, bytes);
    plat_kernel_unlock();
    return rc == 0 ? 0 : -1;
}

int plat_game_write(const plat_game *g, uint64_t at, const void *buf, size_t bytes)
{
    plat_kernel_lock();
    int rc = mdbg_copyin(g->pid, buf, (intptr_t)at, bytes);
    plat_kernel_unlock();
    return rc == 0 ? 0 : -1;
}

static int sections_ok(const game_object *o, const game_section *list)
{
    uint64_t at = o->mapbase, end = o->mapbase + o->mapsize;
    for (int i = 0; i < SECTIONS; i++) {
        if (list[i].start < at || list[i].start >= end || list[i].start % IG_PAGE || !list[i].bytes || list[i].bytes > end - list[i].start)
            return 0;
        at = list[i].start + list[i].bytes;
    }
    return 1;
}

static int game_target(void *ctx, ig_target *out)
{
    game_object o;
    game_section list[SECTIONS];
    int pid = ((plat_game *)ctx)->pid;
    memset(&o, 0, sizeof(o));
    if (!record_fresh(pid))
        return -1;
    plat_kernel_lock();
    int rc = kernel_dynlib_obj(pid, MODULE_IS_GAME, &o);
    if (rc == 0)
        rc = (uint32_t)o.section_count == SECTIONS && o.sections ? kernel_copyout((intptr_t)o.sections, list, sizeof(list)) : -1;
    plat_kernel_unlock();
    if (rc != 0 || !o.mapbase || !o.mapsize || !sections_ok(&o, list))
        return -1;
    g_code = list[SECTION_CODE];
    out->data = list[SECTION_IMPORTS].start;
    out->data_bytes = (list[SECTION_DATA].start + list[SECTION_DATA].bytes - out->data) & ~7ull;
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

static uint64_t game_symbol(void *ctx, const char *library, const char *name)
{
    return in_library(((plat_game *)ctx)->pid, library, name);
}

static int game_answers(void *ctx)
{
    const uint64_t args[6] = {0};
    uint64_t pid = 0;
    return ig_trace_call(&g_trace, g_syscall_at, SYS_getpid, args, &pid) == 0 && (int)pid == ((plat_game *)ctx)->pid ? 0 : -1;
}

static int game_map(void *ctx, size_t bytes, uint64_t *at)
{
    (void)ctx;
    const uint64_t args[6] = {0, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, (uint64_t)-1, 0};
    return ig_trace_call(&g_trace, g_syscall_at, SYS_mmap, args, at);
}

static int game_unmap(void *ctx, uint64_t at, size_t bytes)
{
    (void)ctx;
    const uint64_t args[6] = {at, bytes, 0, 0, 0, 0};
    uint64_t rc = 0;
    return ig_trace_call(&g_trace, g_syscall_at, SYS_munmap, args, &rc) == 0 && rc == 0 ? 0 : -1;
}

static int game_protection(void *ctx, uint64_t at, size_t bytes)
{
    plat_kernel_lock();
    int prot = kernel_get_vmem_protection(((plat_game *)ctx)->pid, (intptr_t)at, bytes);
    plat_kernel_unlock();
    return prot;
}

static int game_protect(void *ctx, uint64_t at, size_t bytes, int prot)
{
    plat_kernel_lock();
    int rc = kernel_mprotect(((plat_game *)ctx)->pid, (intptr_t)at, bytes, prot);
    plat_kernel_unlock();
    return rc == 0 ? 0 : -1;
}

static int game_step(void *ctx, uint64_t at, uint64_t *next, uint32_t *value)
{
    ig_regs after, r = {.rip = at};
    (void)ctx;
    if (ig_trace_run(&g_trace, &r, &after) != 0)
        return -1;
    *next = after.rip;
    *value = (uint32_t)after.rax;
    return 0;
}

void plat_game_ops(plat_game *g, ig_ops *out)
{
    *out = (ig_ops){
        .ctx = g,
        .target = game_target,
        .symbol = game_symbol,
        .read = game_read,
        .hold = game_hold,
        .ready = game_ready,
        .answers = game_answers,
        .release = game_release,
        .held_read = game_held_read,
        .held_write = game_held_write,
        .map = game_map,
        .unmap = game_unmap,
        .protection = game_protection,
        .protect = game_protect,
        .step = game_step,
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
