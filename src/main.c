#include "api.h"
#include "core/auth.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/jobs.h"
#include "core/log.h"
#include "features/moves.h"
#include "features/pkg.h"
#include "features/services.h"
#include "features/smp.h"
#include "features/debuglog.h"
#include "features/notices.h"
#include "features/backup.h"
#include "features/live.h"
#include "features/guard.h"
#include "features/ingame.h"
#include "features/awake.h"
#include "features/lossless.h"
#include "features/lossless_convert.h"
#include "features/payloads.h"
#include "features/remote.h"
#include "features/savedata.h"
#include "features/tile.h"
#include "net/https.h"
#include "platform/platform.h"
#include "toolbox/toolbox.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>

extern const http_asset g_assets[];
extern const int g_assets_count;

static volatile sig_atomic_t g_quit;

static void on_signal(int sig)
{
    (void)sig;
    g_quit = 1;
}

static void *reopen_browser(void *arg)
{
    int port = (int)(intptr_t)arg;
    char url[64];
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/", port);
    sleep_ms(1500);
    if (plat_browser_reopen(url) != 0)
        log_msg("browser: kept the page that ran the jailbreak");
    return NULL;
}

static void reopen_browser_soon(int port)
{
    thread_spawn(NULL, PS5T_STACK_SMALL, reopen_browser, (void *)(intptr_t)port);
}

int main(int argc, char **argv)
{
    int boot_autoload = 0;
    for (int i = 1; i < argc; i++)
        boot_autoload |= strcmp(argv[i], "--autoload") == 0;
    plat_boot_mark("enter");
    plat_init();
    plat_boot_mark("platform");
    struct rlimit rl;
    if (getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_cur < 1024 && rl.rlim_max > rl.rlim_cur) {
        rl.rlim_cur = rl.rlim_max < 1024 ? rl.rlim_max : 1024;
        setrlimit(RLIMIT_NOFILE, &rl);
    }
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);
    if (fs_mkdirs(ps5t_data_dir(), 0755) != 0) {
        fprintf(stderr, "ps5-tools: cannot create %s\n", ps5t_data_dir());
        return 1;
    }
    char path[PS5T_PATH_MAX];
    config_path(path, sizeof(path), "ps5-tools.log");
    log_init(path);
    plat_boot_mark("log");
    config_load();
    auth_load();
    debuglog_apply();
    plat_boot_mark("config");
    ps5t_config cfg;
    config_get(&cfg);
    int nroutes = 0;
    const http_route *routes = api_routes(&nroutes);
    int nstreams = 0;
    const http_route *streams = api_streams(&nstreams);
    httpd_set_streams(streams, nstreams);
    httpd_set_guard(api_guard);
    int bound = -1;
    for (int i = 0; i < 40 && bound != 0 && !g_quit; i++) {
        if (i)
            sleep_ms(500);
        bound = httpd_start(cfg.http_port, routes, nroutes, g_assets, g_assets_count);
    }
    if (bound != 0) {
        log_msg("http: port %d unavailable, another instance may be running", cfg.http_port);
        i18n_notify(NOTE_SYSTEM, "notify.already_running", NULL, 0);
        return 1;
    }
    saves_recover();
    backup_clean_temp();
    lossless_init();
    lossless_convert_load();
    plat_boot_mark("saves");
    int nlauncher = 0;
    const http_route *lroutes = tile_launcher_routes(&nlauncher);
    if (httpd_start_local(plat_launcher_port(), lroutes, nlauncher, g_launcher, g_launcher_count) != 0)
        log_msg("http: launcher port %d unavailable", plat_launcher_port());
    https_init();
    plat_boot_mark("http");
    jobs_start();
    live_start();
    awake_start();
    ingame_start();
    plat_boot_mark("jobs");
    payloads_init();
    api_set_ready();
    guard_start(boot_autoload);
    payloads_set_restart_hook(api_restart_self);
    lossless_convert_start();
    smp_proxy_refresh();
    services_start();
    plat_boot_mark("payloads");
    backup_start_scheduler();
    plat_boot_mark("backup");
    toolbox_start();
    plat_boot_mark("toolbox");
    remote_reload();
    if (boot_autoload) {
        payloads_boot_autoload_submit();
        reopen_browser_soon(cfg.http_port);
    }
    plat_boot_mark("ready");
    char port[16];
    snprintf(port, sizeof(port), "%d", cfg.http_port);
    i18n_arg args[] = {{"port", port}};
    i18n_notify(NOTE_SYSTEM, "notify.started", args, 1);
    log_msg("PS5-Tools listening on port %d (%s)", cfg.http_port, plat_name());
    for (unsigned tick = 0; !g_quit; tick++) {
        sleep_ms(500);
        notices_tick();
        if (tick % 10 == 9)
            toolbox_retry();
        if (tick % 20 == 19)
            remote_refresh();
    }
    int power = api_power_action();
    log_msg("shutting down");
    lossless_convert_stop();
    guard_stop(power == 1);
    live_stop();
    ingame_stop();
    pkg_stop();
    moves_stop();
    httpd_stop();
    remote_stop();
    services_stop();
    toolbox_stop();
    backup_stop_scheduler();
    payloads_stop();
    jobs_stop();
    https_term();
    if (power == 2)
        log_msg("rebooting");
    debuglog_stop();
    if (power == 2) {
        fflush(NULL);
        sync();
        plat_reboot();
    }
    fflush(NULL);
    sync();
    _exit(0);
}
