#include "discfix.h"

#include "../core/jobs.h"
#include "../core/log.h"
#include "../core/util.h"
#include "../platform/platform.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#ifdef PS5T_HOST
#include <unistd.h>

static int valid_ipv4(const char *s)
{
    if (!s || !*s)
        return 0;
    int octets = 0, digits = 0, val = 0;
    for (const char *p = s;; p++) {
        if (*p >= '0' && *p <= '9') {
            if (++digits > 3)
                return 0;
            val = val * 10 + (*p - '0');
        } else if (*p == '.' || *p == '\0') {
            if (digits == 0 || val > 255)
                return 0;
            octets++;
            digits = 0;
            val = 0;
            if (*p == '\0')
                break;
        } else {
            return 0;
        }
    }
    return octets == 4;
}

static int valid_mac(const char *s)
{
    if (!s || !*s)
        return 0;
    int groups = 0, hex = 0;
    for (const char *p = s;; p++) {
        if (isxdigit((unsigned char)*p)) {
            if (++hex > 2)
                return 0;
        } else if (*p == ':' || *p == '-' || *p == '\0') {
            if (hex == 0)
                return 0;
            groups++;
            hex = 0;
            if (*p == '\0')
                break;
        } else {
            return 0;
        }
    }
    return groups == 6;
}

static int valid_fw(const char *s)
{
    if (!s || !*s || strlen(s) > 7)
        return 0;
    for (const char *p = s; *p; p++)
        if (!((*p >= '0' && *p <= '9') || *p == '.'))
            return 0;
    return 1;
}

static int dir_has_tool(const char *dir, char *out, size_t cap)
{
    char path[PS5T_PATH_MAX];
    snprintf(path, sizeof(path), "%s/fix-disc-drive.sh", dir);
    if (!fs_is_file(path))
        return 0;
    str_copy(out, cap, dir);
    return 1;
}

static int discfix_tool_dir(char *out, size_t cap)
{
    const char *env = getenv("PS5T_DISCFIX_DIR");
    if (env && env[0] && dir_has_tool(env, out, cap))
        return 1;

    char base[PS5T_PATH_MAX];
    ssize_t len = readlink("/proc/self/exe", base, sizeof(base) - 1);
    if (len <= 0)
        return 0;
    base[len] = '\0';
    char *slash = strrchr(base, '/');
    if (slash)
        *slash = '\0';

    static const char *rel[] = {
        "tools/disc-fix",
        "../tools/disc-fix",
        "../../tools/disc-fix",
        "../../../tools/disc-fix",
    };
    for (size_t i = 0; i < sizeof(rel) / sizeof(rel[0]); i++) {
        char dir[PS5T_PATH_MAX];
        snprintf(dir, sizeof(dir), "%s/%s", base, rel[i]);
        if (dir_has_tool(dir, out, cap))
            return 1;
    }
    return 0;
}

int discfix_available(void)
{
    if (plat_is_console())
        return 0;
    char dir[PS5T_PATH_MAX];
    return discfix_tool_dir(dir, sizeof(dir));
}

static int build_cmd(char *cmd, size_t cap, const char *dir, const char *args)
{
    const char *pre = (geteuid() == 0) ? "" : "pkexec ";
    int n = snprintf(cmd, cap, "%s'%s/fix-disc-drive.sh' %s 2>&1", pre, dir, args);
    return n > 0 && (size_t)n < cap;
}

int discfix_netinfo(const char *ps5_ip, sbuf *out, char *err, size_t cap)
{
    if (!valid_ipv4(ps5_ip)) {
        str_copy(err, cap, "error.bad_request");
        return -1;
    }
    char dir[PS5T_PATH_MAX];
    if (!discfix_tool_dir(dir, sizeof(dir))) {
        str_copy(err, cap, "discfix.error.unavailable");
        return -1;
    }
    char args[128];
    snprintf(args, sizeof(args), "--netinfo --ps5-ip %s", ps5_ip);
    char cmd[PS5T_PATH_MAX + 160];
    if (!build_cmd(cmd, sizeof(cmd), dir, args)) {
        str_copy(err, cap, "discfix.error.unavailable");
        return -1;
    }
    char plain[PS5T_PATH_MAX + 160];
    snprintf(plain, sizeof(plain), "'%s/fix-disc-drive.sh' %s 2>/dev/null", dir, args);
    FILE *fp = popen(plain, "r");
    if (!fp) {
        str_copy(err, cap, "discfix.error.unavailable");
        return -1;
    }
    char buf[4096];
    size_t got = 0;
    while (fgets(buf, sizeof(buf), fp))
        if (buf[0] == '{') {
            sb_puts(out, buf);
            got++;
        }
    int rc = pclose(fp);
    if (got == 0 || rc != 0) {
        sb_reset(out);
        int missing = rc != -1 && WIFEXITED(rc) && WEXITSTATUS(rc) == 127;
        str_copy(err, cap, missing ? "discfix.error.tools" : "discfix.error.netinfo");
        return -1;
    }
    return 0;
}

typedef struct {
    char ip[24];
    char mac[24];
    char fw[8];
} discfix_arg;

static void discfix_arg_free(void *p)
{
    free(p);
}

static void trim_eol(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r'))
        s[--n] = '\0';
}

static const char *const DISCFIX_PROGRESS[] = {
    "discfix.progress.starting",
    "discfix.progress.ready",
    "discfix.progress.waiting_boot",
    "discfix.progress.stage1",
    "discfix.progress.leak",
    "discfix.progress.rop",
    "discfix.progress.kaslr",
    "discfix.progress.kernel",
    "discfix.progress.jailbroken",
    "discfix.progress.sending",
    "discfix.progress.done",
    "discfix.progress.failed",
};

static int discfix_known_key(const char *key)
{
    for (size_t i = 0; i < sizeof(DISCFIX_PROGRESS) / sizeof(DISCFIX_PROGRESS[0]); i++)
        if (strcmp(key, DISCFIX_PROGRESS[i]) == 0)
            return 1;
    return 0;
}

static int discfix_job(job *j, void *argp, sbuf *res, char *err, size_t cap)
{
    discfix_arg *a = argp;
    char dir[PS5T_PATH_MAX];
    if (!discfix_tool_dir(dir, sizeof(dir))) {
        str_copy(err, cap, "discfix.error.unavailable");
        return -1;
    }

    char args[192];
    int n = snprintf(args, sizeof(args), "--no-prompt --ps5-ip %s --firmware %s", a->ip, a->fw);
    if (a->mac[0])
        snprintf(args + n, sizeof(args) - n, " --mac %s", a->mac);

    char cmd[PS5T_PATH_MAX + 256];
    if (!build_cmd(cmd, sizeof(cmd), dir, args)) {
        str_copy(err, cap, "discfix.error.unavailable");
        return -1;
    }

    job_progress(j, 5, "discfix.progress.starting", NULL);
    log_msg("discfix: running the fix for %s (fw %s)", a->ip, a->fw);

    FILE *fp = popen(cmd, "r");
    if (!fp) {
        str_copy(err, cap, "discfix.error.spawn");
        return -1;
    }
    char line[1024];
    while (fgets(line, sizeof(line), fp)) {
        trim_eol(line);
        if (strncmp(line, "@@PROGRESS ", 11) == 0) {
            int pct = 0;
            char key[128] = {0};
            if (sscanf(line + 11, "%d %127s", &pct, key) == 2 && discfix_known_key(key))
                job_progress(j, pct, key, NULL);
        } else if (line[0]) {
            log_msg("discfix: %s", line);
        }
    }
    int rc = pclose(fp);
    int code = (rc == -1) ? -1 : WEXITSTATUS(rc);
    if (code != 0) {
        log_msg("discfix: fix failed (exit %d)", code);
        str_copy(err, cap, "discfix.error.failed");
        return -1;
    }
    log_msg("discfix: bypass delivered");
    sb_puts(res, "{\"ok\":true}");
    return 0;
}

int discfix_run_submit(const char *ps5_ip, const char *mac, const char *fw)
{
    if (!discfix_available())
        return -1;
    if (!valid_ipv4(ps5_ip))
        return -2;
    if (mac && mac[0] && !valid_mac(mac))
        return -2;
    if (fw && fw[0] && !valid_fw(fw))
        return -2;
    if (jobs_active("discfix.run"))
        return -1;

    discfix_arg *a = calloc(1, sizeof(*a));
    if (!a)
        return -1;
    str_copy(a->ip, sizeof(a->ip), ps5_ip);
    if (mac && mac[0])
        str_copy(a->mac, sizeof(a->mac), mac);
    str_copy(a->fw, sizeof(a->fw), (fw && fw[0]) ? fw : "13.20");
    return jobs_submit("discfix.run", LANE_LOCAL, discfix_job, a, discfix_arg_free);
}

#else

int discfix_available(void)
{
    return 0;
}

int discfix_netinfo(const char *ps5_ip, sbuf *out, char *err, size_t cap)
{
    (void)ps5_ip;
    (void)out;
    str_copy(err, cap, "discfix.error.unavailable");
    return -1;
}

int discfix_run_submit(const char *ps5_ip, const char *mac, const char *fw)
{
    (void)ps5_ip;
    (void)mac;
    (void)fw;
    return -1;
}

#endif
