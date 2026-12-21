#include "ingame.h"
#include "platform.h"
#include "../core/util.h"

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
#define STOP_WAIT_MS 1500
#define STEP_WAIT_MS 300
#define DETACH_TRIES 4
#define GETPID_NID "HoLVWNanBBc"
#define SYSCALL_AT 0xa
#define CARRY 1u
#define MODULE_IS_GAME 0u
#define THREADS_MAX 3072
#define CORES 8
#define USAGE_PAUSE_MS 5000

typedef struct {
    uint64_t next;
    uint64_t path;
    uint64_t unknown0[2];
    uint32_t refcount;
    uint64_t handle;
    uint64_t mapbase;
    uint64_t mapsize;
    uint64_t textsize;
    uint64_t rest[64];
} game_object;

int kernel_dynlib_obj(int pid, unsigned int handle, void *obj);
int sceKernelGetAppInfo(int pid, void *info);
uint64_t sceKernelGetTscFrequency(void);

static int process(int pid, struct kinfo_proc *out)
{
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, pid};
    size_t len = sizeof(*out);
    memset(out, 0, sizeof(*out));
    if (sysctl(mib, 4, out, &len, NULL, 0) != 0 || len < offsetof(struct kinfo_proc, ki_comm) + sizeof(out->ki_comm) || out->ki_pid != pid)
        return -1;
    return 0;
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
    intptr_t known = kernel_get_proc(pid);
    intptr_t at = (intptr_t)kernel_getlong((intptr_t)KERNEL_ADDRESS_ALLPROC);
    for (int i = 0; at && i < 4096; i++) {
        if ((int)kernel_getint(at + (intptr_t)KERNEL_OFFSET_PROC_P_PID) == pid)
            return at == known;
        at = (intptr_t)kernel_getlong(at);
    }
    return 0;
}

static int trace(int request, int pid, void *addr, int data)
{
    int self = getpid(), e;
    uint8_t caps[16], all[16];
    memset(all, 0xff, sizeof(all));
    uint64_t authid = kernel_get_ucred_authid(self);
    if (!authid || kernel_get_ucred_caps(self, caps) != 0 || kernel_set_ucred_authid(self, TRACE_AUTHID) != 0)
        return -1;
    int rc = -1;
    e = EPERM;
    if (kernel_set_ucred_caps(self, all) == 0) {
        rc = (int)syscall(SYS_ptrace, request, pid, addr, data);
        e = errno;
    }
    if (kernel_set_ucred_caps(self, caps) != 0)
        rc = -1;
    if (kernel_set_ucred_authid(self, authid) != 0)
        rc = -1;
    errno = e;
    return rc;
}

static int wait_stop(int pid, int ms)
{
    int64_t until = now_mono_ms() + ms;
    for (;;) {
        int status = 0;
        int got = waitpid(pid, &status, WNOHANG);
        if (got == pid)
            return WIFSTOPPED(status) ? WSTOPSIG(status) : -1;
        if (got < 0 && errno != EINTR)
            return -1;
        if (now_mono_ms() > until)
            return 0;
        usleep(200);
    }
}

static void let_go(int pid, int sig)
{
    int asked = 0;
    for (int i = 0; i < DETACH_TRIES && trace(PT_DETACH, pid, (void *)1, sig) != 0 && errno == EBUSY; i++) {
        asked = kill(pid, SIGSTOP) == 0;
        wait_stop(pid, STOP_WAIT_MS);
    }
    if (asked)
        kill(pid, SIGCONT);
}

static int single_step(int pid)
{
    if (trace(PT_STEP, pid, (void *)1, 0) != 0)
        return -1;
    int sig = wait_stop(pid, STEP_WAIT_MS);
    if (sig == SIGTRAP)
        return 0;
    if (sig == 0) {
        kill(pid, SIGSTOP);
        sig = wait_stop(pid, STOP_WAIT_MS);
        if (sig == SIGTRAP)
            kill(pid, SIGCONT);
        return 1;
    }
    return -1;
}

static int game_hold(void *ctx)
{
    plat_game *g = ctx;
    if (!plat_game_alive(g) || !record_fresh(g->pid) || trace(PT_ATTACH, g->pid, NULL, 0) != 0)
        return -1;
    int sig = wait_stop(g->pid, STOP_WAIT_MS);
    if (sig <= 0) {
        let_go(g->pid, 0);
        kill(g->pid, SIGCONT);
        return -1;
    }
    if (sig != SIGSTOP) {
        let_go(g->pid, sig);
        kill(g->pid, SIGCONT);
        return 1;
    }
    int rc = single_step(g->pid);
    if (rc != 0)
        let_go(g->pid, 0);
    return rc;
}

static void game_release(void *ctx)
{
    let_go(((plat_game *)ctx)->pid, 0);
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

static int game_held_write(void *ctx, uint64_t at, const void *buf, size_t bytes)
{
    return transfer(((plat_game *)ctx)->pid, PIOD_WRITE_D, at, (void *)(uintptr_t)buf, bytes);
}

static int game_read(void *ctx, uint64_t at, void *buf, size_t bytes)
{
    return mdbg_copyout(((plat_game *)ctx)->pid, (intptr_t)at, buf, bytes) == 0 ? 0 : -1;
}

int plat_game_write(const plat_game *g, uint64_t at, const void *buf, size_t bytes)
{
    return mdbg_copyin(g->pid, buf, (intptr_t)at, bytes) == 0 ? 0 : -1;
}

static int game_target(void *ctx, ig_target *out)
{
    game_object o;
    memset(&o, 0, sizeof(o));
    if (kernel_dynlib_obj(((plat_game *)ctx)->pid, MODULE_IS_GAME, &o) != 0 || !o.mapbase || o.textsize >= o.mapsize)
        return -1;
    uint64_t skip = (o.textsize + IG_PAGE - 1) & ~(uint64_t)(IG_PAGE - 1);
    if (skip >= o.mapsize)
        return -1;
    out->data = o.mapbase + skip;
    out->data_bytes = (o.mapsize - skip) & ~7ull;
    return 0;
}

static uint64_t in_library(int pid, const char *library, const char *name)
{
    uint32_t handle = 0;
    if (kernel_dynlib_handle(pid, library, &handle) != 0)
        return 0;
    return (uint64_t)kernel_dynlib_dlsym(pid, handle, name);
}

static uint64_t game_symbol(void *ctx, const char *library, const char *name)
{
    return in_library(((plat_game *)ctx)->pid, library, name);
}

static int run_one(int pid, struct reg *r, struct reg *after)
{
    struct reg before;
    if (trace(PT_GETREGS, pid, &before, 0) != 0)
        return -1;
    struct reg use = before;
    use.r_rip = r->r_rip;
    use.r_rax = r->r_rax;
    use.r_rdi = r->r_rdi;
    use.r_rsi = r->r_rsi;
    use.r_rdx = r->r_rdx;
    use.r_r10 = r->r_r10;
    use.r_r8 = r->r_r8;
    use.r_r9 = r->r_r9;
    int bad = trace(PT_SETREGS, pid, &use, 0) != 0 || single_step(pid) != 0 || trace(PT_GETREGS, pid, after, 0) != 0;
    return trace(PT_SETREGS, pid, &before, 0) != 0 || bad ? -1 : 0;
}

static int remote_syscall(int pid, struct reg *r, uint64_t *result)
{
    static const uint8_t opcode[2] = {0x0f, 0x05};
    uint8_t seen[2] = {0};
    uint32_t handle = 0;
    struct reg after;
    if (kernel_dynlib_handle(pid, "libkernel.sprx", &handle) != 0)
        return -1;
    intptr_t at = kernel_dynlib_resolve(pid, handle, GETPID_NID);
    if (!at || transfer(pid, PIOD_READ_D, (uint64_t)at + SYSCALL_AT, seen, 2) != 0 || memcmp(seen, opcode, 2) != 0)
        return -1;
    r->r_rip = at + SYSCALL_AT;
    if (run_one(pid, r, &after) != 0 || after.r_rip != at + SYSCALL_AT + 2 || after.r_rflags & CARRY)
        return -1;
    *result = (uint64_t)after.r_rax;
    return 0;
}

static int game_map(void *ctx, size_t bytes, uint64_t *at)
{
    struct reg r;
    memset(&r, 0, sizeof(r));
    r.r_rax = SYS_mmap;
    r.r_rsi = (register_t)bytes;
    r.r_rdx = PROT_READ | PROT_WRITE;
    r.r_r10 = MAP_PRIVATE | MAP_ANONYMOUS;
    r.r_r8 = -1;
    return remote_syscall(((plat_game *)ctx)->pid, &r, at);
}

static int game_unmap(void *ctx, uint64_t at, size_t bytes)
{
    struct reg r;
    uint64_t rc = 0;
    memset(&r, 0, sizeof(r));
    r.r_rax = SYS_munmap;
    r.r_rdi = (register_t)at;
    r.r_rsi = (register_t)bytes;
    return remote_syscall(((plat_game *)ctx)->pid, &r, &rc) == 0 && rc == 0 ? 0 : -1;
}

static int game_protection(void *ctx, uint64_t at, size_t bytes)
{
    return kernel_get_vmem_protection(((plat_game *)ctx)->pid, (intptr_t)at, bytes);
}

static int game_protect(void *ctx, uint64_t at, size_t bytes, int prot)
{
    return kernel_mprotect(((plat_game *)ctx)->pid, (intptr_t)at, bytes, prot) == 0 ? 0 : -1;
}

static int game_step(void *ctx, uint64_t at, uint64_t *next, uint32_t *value)
{
    struct reg r, after;
    memset(&r, 0, sizeof(r));
    r.r_rip = (register_t)at;
    if (run_one(((plat_game *)ctx)->pid, &r, &after) != 0)
        return -1;
    *next = (uint64_t)after.r_rip;
    *value = (uint32_t)after.r_rax;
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
