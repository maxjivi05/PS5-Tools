#ifndef PS5T_PLATFORM_H
#define PS5T_PLATFORM_H

#include <stddef.h>
#include <stdint.h>

#define PLAT_MAX_USERS 16
#define PLAT_MAX_TITLES 16
#define PLAT_ERR_INIT_TIMEOUT (-2)
#define PLAT_ERR_CALL_TIMEOUT (-3)
#define PLAT_ERR_BUSY (-4)
#define PLAT_ERR_IO (-5)
#define PLAT_TILE_ID "PSTL00001"
#define PLAT_LAUNCHER_PORT 18190

#define PLAT_PROC_NAME 32

typedef struct {
    int pid;
    char name[PLAT_PROC_NAME];
} plat_proc;

typedef struct {
    uint32_t id;
    char hex[16];
    char name[64];
} plat_user;

typedef struct {
    char url[256];
    char name[128];
    char content_id[48];
} plat_pkg;

typedef struct {
    char state[16];
    int64_t done;
    int64_t total;
    int promote;
    int error;
} plat_pkg_state;

int plat_init(void);
void plat_boot_mark(const char *step);
const char *plat_name(void);
int plat_is_console(void);
int plat_list_users(plat_user *out, int max);
int plat_running_titles(char (*ids)[16], int max);
int plat_title_running(const char *title_id);
int plat_title_sandbox(const char *title_id, char *out, size_t cap);
int plat_console_model(char *out, size_t cap);
void plat_notify(const char *msg);
const char *plat_self_elf(void);
int plat_reboot(void);
int plat_power_tick(void);
int plat_rest(void);
int plat_open_browser(const char *url);
int plat_browser_reopen(const char *url);
int plat_launcher_port(void);
int64_t plat_wall_clock(void);
int plat_uninstall_app(const char *title_id);
int plat_pkg_install(plat_pkg *pkg);
int plat_pkg_status(const char *content_id, plat_pkg_state *out);
int plat_tile_register(const char *title_id);
int plat_tile_unregister(const char *title_id);
int plat_tile_install(void);
int plat_browser_cache_repair(void);
int plat_tile_remove(void);
int plat_tile_status(int *installed, int *current);
int64_t plat_boot_time(void);
int plat_same_boot(int64_t a, int64_t b);
int plat_kstuff_loaded(void);
int plat_firmware(void);
int plat_proc_list(plat_proc *out, int max);
int plat_proc_signal(int pid, int sig);
int plat_listen_ports(uint16_t *out, int max);

#define PLAT_RP_PAIRED 2
#define PLAT_RP_FAILED 3
#define PLAT_RP_ABORTED 4

int plat_rp_pin(uint32_t *pin, uint8_t account[8], const char **err);
int plat_rp_connected(void);
int plat_klog_open(void);
void plat_boot_log_path(char *out, size_t cap);
int plat_temperature(int *cpu, int *soc);
int plat_rp_confirm(uint32_t *status, uint32_t *code);

#endif
