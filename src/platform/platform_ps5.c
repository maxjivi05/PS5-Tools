#include "platform.h"
#include "kernel_lock.h"
#include "../core/util.h"
#include "../core/log.h"

#include <errno.h>
#include <ps5/kernel.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/user.h>
#include <time.h>
#include <dlfcn.h>
#include <unistd.h>

typedef struct notify_request {
    char useless1[45];
    char message[3075];
} notify_request_t;

int sceKernelSendNotificationRequest(int, notify_request_t *, size_t, int);
int sceUserServiceInitialize(void *);
int sceUserServiceGetUserName(int, char *, size_t);
int sceSystemServiceRequestReboot(void);
int sceSystemServicePowerTick(void);
int sceAppInstUtilInitialize(void);
int sceAppInstUtilAppUnInstall(const char *);
int sceAppInstUtilAppInstallAll(void *);

typedef struct {
    const char *uri;
    const char *ex_uri;
    const char *scenario_id;
    const char *content_id;
    const char *content_name;
    const char *icon_url;
    uint64_t zero[8];
} pkg_meta;

typedef struct {
    char content_id[0x30];
    int content_type;
    int content_platform;
} pkg_info;

typedef struct {
    char languages[30][8];
    char scenario_ids[64][3];
    char content_ids[64][0x30];
    unsigned char rest[6480];
} pkg_playgo;

typedef struct {
    char status[16];
    char src_type[8];
    uint32_t remain_time;
    uint64_t downloaded_size;
    uint64_t initial_chunk_size;
    uint64_t total_size;
    uint32_t promote_progress;
    struct {
        int code;
        int version;
        char description[512];
        char type[9];
    } error;
    int local_copy_percent;
    uint8_t is_copy_only;
    uint8_t room[256];
} pkg_status;

_Static_assert(sizeof(pkg_meta) == 0x70, "pkg_meta");
_Static_assert(offsetof(pkg_status, downloaded_size) == 32, "pkg_status");

int sceAppInstUtilInstallByPackage(pkg_meta *, pkg_info *, pkg_playgo *);
int sceAppInstUtilGetInstallStatus(const char *, pkg_status *);

static pthread_mutex_t g_kernel_lock = PTHREAD_MUTEX_INITIALIZER;

void plat_kernel_lock(void)
{
    pthread_mutex_lock(&g_kernel_lock);
}

void plat_kernel_unlock(void)
{
    pthread_mutex_unlock(&g_kernel_lock);
}

static intptr_t dyn_sym(const char *lib, const char *nid, const char *name)
{
    uint32_t handle;
    intptr_t p = 0;
    plat_kernel_lock();
    if (kernel_dynlib_handle(-1, lib, &handle) == 0) {
        p = nid ? kernel_dynlib_resolve(-1, handle, nid) : 0;
        if (!p && name)
            p = kernel_dynlib_dlsym(-1, handle, name);
    }
    plat_kernel_unlock();
    return p;
}

int plat_console_model(char *out, size_t cap)
{
    char model[256] = "";
    int (*fn)(char *) = (int (*)(char *))dyn_sym("libkernel_sys.sprx", NULL, "sceKernelGetHwModelName");
    if (!fn)
        fn = (int (*)(char *))dyn_sym("libkernel.sprx", NULL, "sceKernelGetHwModelName");
    out[0] = 0;
    if (!fn || fn(model) != 0)
        return -1;
    model[sizeof(model) - 1] = 0;
    str_copy(out, cap, model);
    return strncmp(out, "CFI-", 4) == 0 ? 0 : -1;
}

static int install_title_dir(const char *title, const char *dir)
{
    int (*fn)(const char *, const char *, void *) =
        (int (*)(const char *, const char *, void *))dyn_sym("libSceAppInstUtil.sprx", "Wudg3Xe3heE", "sceAppInstUtilAppInstallTitleDir");
    return fn ? fn(title, dir, NULL) : sceAppInstUtilAppInstallAll(NULL);
}

#define SHELLCORE_AUTHID 0x3800000000000010ull

#define APPINST_IDLE 0
#define APPINST_PENDING 1
#define APPINST_READY 2
#define APPINST_INIT_WAIT_MS 10000
#define APPINST_PAUSE_MS 200
#define APPINST_CALL_WAIT_MS 60000

static int g_user_service;
static int g_appinst;
static int g_appinst_rc;
static int g_appinst_cond_ok;
static pthread_once_t g_appinst_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t g_appinst_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_appinst_cond;
static pthread_mutex_t g_sony_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_uninst_busy;
static int g_uninst_rc;
static char g_uninst_title[16];
static int g_uninst_op;
static plat_pkg g_uninst_pkg;

#define APPINST_REMOVE 0
#define APPINST_TITLE_DIR 1
#define APPINST_PACKAGE 2

#define BOOT_LOG "/data/ps5-tools-boot.log"
#define BOOT_LOG_MAX 65536

void plat_boot_mark(const char *step)
{
    int fd = open(BOOT_LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0)
        return;
    struct stat st;
    if (fstat(fd, &st) == 0 && st.st_size > BOOT_LOG_MAX)
        ftruncate(fd, 0);
    char line[160];
    int n = snprintf(line, sizeof(line), "%lld pid=%d %s %s\n", (long long)time(NULL), (int)getpid(), PS5T_VERSION, step);
    if (n > 0 && write(fd, line, (size_t)n) == n)
        fsync(fd);
    close(fd);
}

int plat_init(void)
{
    signal(SIGPIPE, SIG_IGN);
    syscall(SYS_thr_set_name, -1, "ps5-tools.elf");
    ps5t_set_root("");
    g_user_service = sceUserServiceInitialize(NULL) == 0;
    return 0;
}

const char *plat_name(void)
{
    return "ps5";
}

int plat_is_console(void)
{
    return 1;
}

int plat_user_name_lookup(uint32_t id, char *out, size_t cap)
{
    (void)g_user_service;
    if (sceUserServiceGetUserName((int)id, out, cap) != 0) {
        out[0] = 0;
        return -1;
    }
    return 0;
}

int plat_klog_open(void)
{
    return open("/dev/klog", O_RDONLY | O_NONBLOCK);
}

void plat_boot_log_path(char *out, size_t cap)
{
    str_copy(out, cap, BOOT_LOG);
}

int plat_temperature(int *cpu, int *soc)
{
    static int (*cpu_fn)(int *);
    static int (*soc_fn)(int, int *);
    static int looked;
    if (!looked) {
        cpu_fn = (int (*)(int *))dyn_sym("libkernel_sys.sprx", NULL, "sceKernelGetCpuTemperature");
        soc_fn = (int (*)(int, int *))dyn_sym("libkernel_sys.sprx", NULL, "sceKernelGetSocSensorTemperature");
        looked = 1;
    }
    *cpu = *soc = 0;
    int have = cpu_fn && cpu_fn(cpu) == 0;
    have |= soc_fn && soc_fn(0, soc) == 0;
    return have ? 0 : -1;
}

void plat_notify(const char *msg)
{
    notify_request_t req;
    memset(&req, 0, sizeof(req));
    str_copy_utf8(req.message, sizeof(req.message), msg);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

const char *plat_self_elf(void)
{
    return "/data/homebrew/PS5-Tools/eboot.elf";
}

int plat_reboot(void)
{
    if (sceSystemServiceRequestReboot() == 0)
        return 0;
    int (*fn)(void) = (int (*)(void))dyn_sym("libSceSystemService.sprx", NULL, "sceSystemStateMgrReboot");
    return fn ? fn() : -1;
}

int plat_power_tick(void)
{
    return sceSystemServicePowerTick();
}

int plat_rest(void)
{
    int (*fn)(void) = (int (*)(void))dyn_sym("libSceSystemService.sprx", NULL, "sceSystemStateMgrEnterStandby");
    return fn ? fn() : -1;
}

int plat_launcher_port(void)
{
    return PLAT_LAUNCHER_PORT;
}

int64_t plat_wall_clock(void)
{
    return now_unix();
}

int plat_open_browser(const char *url)
{
    int (*fn)(const char *) = (int (*)(const char *))dyn_sym("libSceSystemService.sprx", NULL, "sceSystemServiceLaunchWebBrowser");
    return fn ? fn(url) : -1;
}

int sceKernelLoadStartModule(const char *, size_t, const void *, uint32_t, const void *, int *);
int sceUserServiceGetInitialUser(int *);
int sceUserServiceGetForegroundUser(int *);

#define WEB_PROCESS "SceNKWebProcess"
#define WEB_CLOSE_WAIT_MS 8000

typedef struct {
    unsigned int size;
    uint32_t user;
} shellui_uri_param;

static int web_process_running(void)
{
    plat_proc *procs = calloc(512, sizeof(plat_proc));
    if (!procs)
        return -1;
    int n = plat_proc_list(procs, 512);
    int found = 0;
    for (int i = 0; i < n && !found; i++)
        found = strcmp(procs[i].name, WEB_PROCESS) == 0;
    free(procs);
    return n < 0 ? -1 : found;
}

static int go_home(void)
{
    int module = sceKernelLoadStartModule("/system_ex/common_ex/lib/libSceShellUIUtil.sprx", 0, NULL, 0, NULL, NULL);
    if (module < 0)
        return -1;
    plat_kernel_lock();
    int (*init)(void) = (int (*)(void))kernel_dynlib_dlsym(-1, (uint32_t)module, "sceShellUIUtilInitialize");
    int (*launch)(const char *, shellui_uri_param *) =
        (int (*)(const char *, shellui_uri_param *))kernel_dynlib_dlsym(-1, (uint32_t)module, "sceShellUIUtilLaunchByUri");
    plat_kernel_unlock();
    if (!init || !launch)
        return -1;
    shellui_uri_param param;
    memset(&param, 0, sizeof(param));
    param.size = sizeof(param);
    init();
    int uid = -1;
    if (sceUserServiceGetForegroundUser(&uid) != 0 || uid <= 0)
        sceUserServiceGetInitialUser(&uid);
    param.user = (uint32_t)uid;
    return launch("pshomeui:navigateToHome?bootCondition=psButton", &param) == 0 ? 0 : -1;
}

int plat_browser_reopen(const char *url)
{
    if (web_process_running() != 1)
        return -1;
    if (go_home() != 0)
        return -1;
    int64_t until = now_mono_ms() + WEB_CLOSE_WAIT_MS;
    while (web_process_running() == 1) {
        if (now_mono_ms() > until)
            return -1;
        sleep_ms(200);
    }
    sleep_ms(600);
    return plat_open_browser(url);
}

static void appinst_cond_init(void)
{
    g_appinst_cond_ok = cond_init_mono(&g_appinst_cond) == 0;
}

static void *appinst_init_main(void *arg)
{
    (void)arg;
    int rc = sceAppInstUtilInitialize();
    pthread_mutex_lock(&g_appinst_lock);
    g_appinst_rc = rc;
    g_appinst = rc == 0 ? APPINST_READY : APPINST_IDLE;
    pthread_cond_broadcast(&g_appinst_cond);
    pthread_mutex_unlock(&g_appinst_lock);
    return NULL;
}

static int appinst_ready(void)
{
    pthread_once(&g_appinst_once, appinst_cond_init);
    if (!g_appinst_cond_ok)
        return -1;
    pthread_mutex_lock(&g_appinst_lock);
    if (g_appinst == APPINST_IDLE) {
        g_appinst = APPINST_PENDING;
        if (thread_spawn(NULL, PS5T_STACK_SMALL, appinst_init_main, NULL) != 0) {
            g_appinst = APPINST_IDLE;
            pthread_mutex_unlock(&g_appinst_lock);
            return -1;
        }
    }
    int64_t until = now_mono_ms() + APPINST_INIT_WAIT_MS;
    while (g_appinst == APPINST_PENDING) {
        int64_t left = until - now_mono_ms();
        if (left <= 0)
            break;
        cond_wait_ms(&g_appinst_cond, &g_appinst_lock, left);
    }
    int rc;
    if (g_appinst == APPINST_READY)
        rc = 0;
    else if (g_appinst == APPINST_PENDING)
        rc = PLAT_ERR_INIT_TIMEOUT;
    else
        rc = g_appinst_rc ? g_appinst_rc : -1;
    pthread_mutex_unlock(&g_appinst_lock);
    return rc;
}

static int install_package(plat_pkg *p)
{
    static pkg_meta meta;
    static pkg_info info;
    static pkg_playgo playgo;
    memset(&meta, 0, sizeof(meta));
    memset(&info, 0, sizeof(info));
    memset(&playgo, 0, sizeof(playgo));
    meta.uri = p->url;
    meta.ex_uri = "";
    meta.scenario_id = "";
    meta.content_id = "";
    meta.content_name = p->name;
    meta.icon_url = "";
    int swap = plat_firmware() < 0x1100;
    uint64_t saved = 0;
    plat_kernel_lock();
    if (swap) {
        saved = kernel_get_ucred_authid(-1);
        swap = saved && kernel_set_ucred_authid(-1, SHELLCORE_AUTHID) == 0;
    }
    plat_kernel_unlock();
    int rc = sceAppInstUtilInstallByPackage(&meta, &info, &playgo);
    if (swap) {
        plat_kernel_lock();
        kernel_set_ucred_authid(-1, saved);
        plat_kernel_unlock();
    }
    info.content_id[sizeof(info.content_id) - 1] = 0;
    if (strlen(info.content_id) == 36)
        str_copy(p->content_id, sizeof(p->content_id), info.content_id);
    return rc;
}

static void *uninst_main(void *arg)
{
    (void)arg;
    int rc = g_uninst_op == APPINST_PACKAGE     ? install_package(&g_uninst_pkg)
             : g_uninst_op == APPINST_TITLE_DIR ? install_title_dir(g_uninst_title, "/user/app/")
                                                : sceAppInstUtilAppUnInstall(g_uninst_title);
    sleep_ms(APPINST_PAUSE_MS);
    pthread_mutex_lock(&g_appinst_lock);
    g_uninst_rc = rc;
    g_uninst_busy = 0;
    pthread_cond_broadcast(&g_appinst_cond);
    pthread_mutex_unlock(&g_appinst_lock);
    return NULL;
}

static int appinst_call(const char *title_id, int op, plat_pkg *pkg)
{
    pthread_mutex_lock(&g_sony_lock);
    pthread_mutex_lock(&g_appinst_lock);
    int busy = g_uninst_busy;
    pthread_mutex_unlock(&g_appinst_lock);
    if (busy) {
        pthread_mutex_unlock(&g_sony_lock);
        return PLAT_ERR_BUSY;
    }
    int rc = appinst_ready();
    if (rc != 0) {
        pthread_mutex_unlock(&g_sony_lock);
        return rc;
    }
    pthread_mutex_lock(&g_appinst_lock);
    str_copy(g_uninst_title, sizeof(g_uninst_title), title_id);
    g_uninst_op = op;
    if (pkg)
        g_uninst_pkg = *pkg;
    g_uninst_busy = 1;
    if (thread_spawn(NULL, PS5T_STACK_SMALL, uninst_main, NULL) != 0) {
        g_uninst_busy = 0;
        pthread_mutex_unlock(&g_appinst_lock);
        pthread_mutex_unlock(&g_sony_lock);
        return -1;
    }
    int64_t until = now_mono_ms() + APPINST_CALL_WAIT_MS;
    while (g_uninst_busy) {
        int64_t left = until - now_mono_ms();
        if (left <= 0)
            break;
        cond_wait_ms(&g_appinst_cond, &g_appinst_lock, left);
    }
    rc = g_uninst_busy ? PLAT_ERR_CALL_TIMEOUT : g_uninst_rc;
    if (pkg && !g_uninst_busy)
        *pkg = g_uninst_pkg;
    pthread_mutex_unlock(&g_appinst_lock);
    pthread_mutex_unlock(&g_sony_lock);
    return rc;
}

int plat_uninstall_app(const char *title_id)
{
    return appinst_call(title_id, APPINST_REMOVE, NULL);
}

int plat_pkg_install(plat_pkg *pkg)
{
    return appinst_call("", APPINST_PACKAGE, pkg);
}

int plat_pkg_status(const char *content_id, plat_pkg_state *out)
{
    memset(out, 0, sizeof(*out));
    pthread_mutex_lock(&g_sony_lock);
    pthread_mutex_lock(&g_appinst_lock);
    int busy = g_uninst_busy;
    pthread_mutex_unlock(&g_appinst_lock);
    int rc = busy ? PLAT_ERR_BUSY : appinst_ready();
    pkg_status *st = rc == 0 ? calloc(1, sizeof(*st)) : NULL;
    if (st) {
        rc = sceAppInstUtilGetInstallStatus(content_id, st);
        st->status[sizeof(st->status) - 1] = 0;
        str_copy(out->state, sizeof(out->state), st->status);
        out->done = (int64_t)st->downloaded_size;
        out->total = (int64_t)st->total_size;
        out->promote = (int)st->promote_progress;
        out->error = st->error.code;
        free(st);
    } else if (rc == 0) {
        rc = -1;
    }
    pthread_mutex_unlock(&g_sony_lock);
    return rc;
}

int plat_tile_register(const char *title_id)
{
    if (!is_title_id(title_id))
        return -1;
    return appinst_call(title_id, APPINST_TITLE_DIR, NULL);
}

int plat_tile_unregister(const char *title_id)
{
    if (!is_title_id(title_id))
        return -1;
    return appinst_call(title_id, APPINST_REMOVE, NULL);
}

int64_t plat_boot_time(void)
{
    int mib[2] = {CTL_KERN, KERN_BOOTTIME};
    struct timeval tv;
    size_t len = sizeof(tv);
    if (sysctl(mib, 2, &tv, &len, NULL, 0) != 0 || len != sizeof(tv))
        return 0;
    return (int64_t)tv.tv_sec;
}

int plat_firmware(void)
{
    plat_kernel_lock();
    uint32_t version = kernel_get_fw_version();
    plat_kernel_unlock();
    return (int)(version >> 16);
}

#define KSTUFF_CHECK_CALL 0xffffffff00000027ull

int plat_kstuff_loaded(void)
{
    register uint64_t r10 __asm__("r10") = 0;
    register uint64_t r8 __asm__("r8") = 0;
    register uint64_t r9 __asm__("r9") = 0;
    uint64_t result;
    unsigned char failed;
    __asm__ __volatile__("syscall"
                         : "=a"(result), "=@ccc"(failed), "+r"(r10), "+r"(r8), "+r"(r9)
                         : "a"(KSTUFF_CHECK_CALL), "D"(0ull), "S"(0ull), "d"(0ull)
                         : "rcx", "r11", "memory");
    return !failed && result == 0;
}

#define PROC_SNAPSHOT_MAX (16u << 20)
#define PROC_SNAPSHOT_TRIES 3

_Static_assert(offsetof(struct kinfo_proc, ki_pid) == 72, "kinfo_proc pid offset");
_Static_assert(offsetof(struct kinfo_proc, ki_comm) == 447, "kinfo_proc comm offset");
_Static_assert(sizeof(((struct kinfo_proc *)0)->ki_comm) <= PLAT_PROC_NAME, "kinfo_proc comm size");

static int proc_parse(const unsigned char *buf, size_t used, plat_proc *out, int max)
{
    const size_t comm_off = offsetof(struct kinfo_proc, ki_comm);
    const size_t comm_len = sizeof(((struct kinfo_proc *)0)->ki_comm);
    size_t off = 0;
    int n = 0;
    while (off < used && n < max) {
        int size;
        if (used - off < sizeof(size))
            return -1;
        memcpy(&size, buf + off, sizeof(size));
        if (size <= 0 || (size_t)size < comm_off + comm_len || (size_t)size > used - off)
            return -1;
        pid_t pid;
        char comm[sizeof(((struct kinfo_proc *)0)->ki_comm)];
        memcpy(&pid, buf + off + offsetof(struct kinfo_proc, ki_pid), sizeof(pid));
        memcpy(comm, buf + off + comm_off, comm_len);
        if (!memchr(comm, 0, comm_len))
            return -1;
        out[n].pid = (int)pid;
        str_copy(out[n].name, sizeof(out[n].name), comm);
        n++;
        off += (size_t)size;
    }
    return n;
}

int plat_listen_ports(uint16_t *out, int max)
{
    if (!out || max <= 0)
        return -1;
    int n = 0;
    for (int port = 1; port <= 65535 && n < max; port++) {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0)
            return -1;
        struct sockaddr_in a;
        memset(&a, 0, sizeof(a));
        a.sin_family = AF_INET;
        a.sin_port = htons((uint16_t)port);
        a.sin_addr.s_addr = htonl(INADDR_ANY);
        if (bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0 && errno == EADDRINUSE)
            out[n++] = (uint16_t)port;
        close(fd);
    }
    return n;
}

int plat_proc_list(plat_proc *out, int max)
{
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    if (!out || max <= 0)
        return -1;
    for (int attempt = 0; attempt < PROC_SNAPSHOT_TRIES; attempt++) {
        size_t cap = 0;
        if (sysctl(mib, 4, NULL, &cap, NULL, 0) != 0 || cap > PROC_SNAPSHOT_MAX)
            return -1;
        if (!cap)
            return 0;
        cap += cap / 8 + 4096;
        if (cap > PROC_SNAPSHOT_MAX)
            cap = PROC_SNAPSHOT_MAX;
        unsigned char *buf = malloc(cap);
        if (!buf)
            return -1;
        size_t used = cap;
        int rc = sysctl(mib, 4, buf, &used, NULL, 0);
        int e = errno;
        if (rc != 0 || used > cap) {
            free(buf);
            if (rc != 0 && e == ENOMEM)
                continue;
            return -1;
        }
        int n = proc_parse(buf, used, out, max);
        free(buf);
        return n;
    }
    return -1;
}

int plat_proc_signal(int pid, int sig)
{
    if (pid <= 1 || pid == (int)getpid())
        return -1;
    return kill((pid_t)pid, sig);
}

#define RP_REG_ENABLE 0x41810000u
#define RP_ERR_ALREADY_INIT 0x80FC0003u
#define RP_ERR_IN_USE 0x80FC0101u

int sceUserServiceGetForegroundUser(int *);
int sceUserServiceGetLoginUserIdList(int *);

typedef int (*rp_init_fn)(void *, size_t);
typedef int (*rp_pin_fn)(uint32_t *);
typedef int (*rp_confirm_fn)(uint32_t *, uint32_t *);
typedef int (*rp_cancel_fn)(int);
typedef int (*rp_status_fn)(int, int *);
typedef int (*reg_get_int_fn)(uint32_t, int *);
typedef int (*reg_set_int_fn)(uint32_t, int);
typedef int (*reg_get_bin_fn)(uint32_t, void *, size_t);

static struct {
    rp_init_fn init;
    rp_pin_fn pin;
    rp_confirm_fn confirm;
    rp_cancel_fn cancel;
    rp_status_fn status;
    reg_get_int_fn get_int;
    reg_set_int_fn set_int;
    reg_get_bin_fn get_bin;
} g_rp;
static pthread_once_t g_rp_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t g_rp_lock = PTHREAD_MUTEX_INITIALIZER;

static void rp_resolve(void)
{
    static const char *const libs[] = {
        "/system/common/lib/libSceRemoteplay.sprx",
        "/system_ex/common/lib/libSceRemoteplay.sprx",
        "/system/priv/lib/libSceRemoteplay.sprx",
    };
    void *lib = NULL;
    plat_kernel_lock();
    for (size_t i = 0; i < sizeof(libs) / sizeof(libs[0]) && !lib; i++)
        lib = dlopen(libs[i], RTLD_NOW | RTLD_GLOBAL);
    if (!lib)
        lib = RTLD_DEFAULT;
    g_rp.init = (rp_init_fn)dlsym(lib, "sceRemoteplayInitialize");
    g_rp.pin = (rp_pin_fn)dlsym(lib, "sceRemoteplayGeneratePinCode");
    g_rp.confirm = (rp_confirm_fn)dlsym(lib, "sceRemoteplayConfirmDeviceRegist");
    g_rp.cancel = (rp_cancel_fn)dlsym(lib, "sceRemoteplayNotifyPinCodeError");
    g_rp.status = (rp_status_fn)dlsym(lib, "sceRemoteplayGetConnectionStatus");
    g_rp.get_int = (reg_get_int_fn)dlsym(RTLD_DEFAULT, "sceRegMgrGetInt");
    g_rp.set_int = (reg_set_int_fn)dlsym(RTLD_DEFAULT, "sceRegMgrSetInt");
    g_rp.get_bin = (reg_get_bin_fn)dlsym(RTLD_DEFAULT, "sceRegMgrGetBin");
    plat_kernel_unlock();
}

static uint32_t rp_slot_key(uint32_t slot, uint32_t base, uint32_t fallback)
{
    return slot >= 1 && slot <= 16 ? (slot - 1) * 0x10000u + base : fallback;
}

static int rp_account_for(int uid, uint8_t account[8])
{
    if (uid <= 0)
        return -1;
    for (uint32_t slot = 1; slot <= 16; slot++) {
        int reg_uid = 0;
        if (g_rp.get_int(rp_slot_key(slot, 0x07800100u, 0x07940100u), &reg_uid) != 0 || reg_uid != uid)
            continue;
        memset(account, 0, 8);
        if (g_rp.get_bin(rp_slot_key(slot, 0x07800500u, 0x07940500u), account, 8) != 0)
            return -1;
        for (int i = 0; i < 8; i++)
            if (account[i])
                return 0;
        return -1;
    }
    return -1;
}

static int rp_find_account(uint8_t account[8])
{
    int uid = -1;
    if (sceUserServiceGetForegroundUser(&uid) == 0 && rp_account_for(uid, account) == 0)
        return 0;
    int ids[16];
    for (int i = 0; i < 16; i++)
        ids[i] = -1;
    if (sceUserServiceGetLoginUserIdList(ids) != 0)
        return -1;
    for (int i = 0; i < 16; i++)
        if (rp_account_for(ids[i], account) == 0)
            return 0;
    return -1;
}

int plat_rp_connected(void)
{
    static int told, up;
    pthread_once(&g_rp_once, rp_resolve);
    if (!g_rp.init || !g_rp.status)
        return -1;
    int uid = -1, state = -1;
    if (sceUserServiceGetForegroundUser(&uid) != 0)
        return -1;
    pthread_mutex_lock(&g_rp_lock);
    uint32_t irc = up ? 0 : (uint32_t)g_rp.init(NULL, 0);
    up = irc == 0 || irc == RP_ERR_ALREADY_INIT;
    int rc = up ? g_rp.status(uid, &state) : (int)irc;
    pthread_mutex_unlock(&g_rp_lock);
    if (rc != 0 && !told) {
        told = 1;
        log_msg("remoteplay: connection state unavailable 0x%08x", (unsigned)rc);
    }
    return rc == 0 ? state > 0 : -1;
}

int plat_rp_pin(uint32_t *pin, uint8_t account[8], const char **err)
{
    pthread_once(&g_rp_once, rp_resolve);
    if (!g_rp.init || !g_rp.pin || !g_rp.get_int || !g_rp.get_bin) {
        log_msg("remoteplay: symbols init=%d pin=%d regint=%d regbin=%d", !!g_rp.init, !!g_rp.pin, !!g_rp.get_int, !!g_rp.get_bin);
        *err = "error.rp_unavailable";
        return -1;
    }
    pthread_mutex_lock(&g_rp_lock);
    int rc = -1;
    if (rp_find_account(account) != 0) {
        log_msg("remoteplay: no account");
        *err = "error.rp_no_account";
        goto out;
    }
    int enabled = 0;
    if (g_rp.set_int && g_rp.get_int(RP_REG_ENABLE, &enabled) == 0 && enabled != 1)
        g_rp.set_int(RP_REG_ENABLE, 1);
    uint32_t irc = (uint32_t)g_rp.init(NULL, 0);
    if (irc != 0 && irc != RP_ERR_ALREADY_INIT) {
        log_msg("remoteplay: initialize 0x%08x", (unsigned)irc);
        *err = "error.rp_unavailable";
        goto out;
    }
    if (g_rp.cancel)
        g_rp.cancel(1);
    uint32_t prc = (uint32_t)g_rp.pin(pin);
    if (prc != 0) {
        log_msg("remoteplay: pin 0x%08x", (unsigned)prc);
        *err = prc == RP_ERR_IN_USE ? "error.rp_in_use" : "error.rp_unavailable";
        goto out;
    }
    *pin %= 100000000u;
    rc = 0;
out:
    pthread_mutex_unlock(&g_rp_lock);
    return rc;
}

int plat_rp_confirm(uint32_t *status, uint32_t *code)
{
    pthread_once(&g_rp_once, rp_resolve);
    *status = 0;
    *code = 0;
    if (!g_rp.confirm)
        return -1;
    pthread_mutex_lock(&g_rp_lock);
    int rc = g_rp.confirm(status, code);
    pthread_mutex_unlock(&g_rp_lock);
    return rc;
}
