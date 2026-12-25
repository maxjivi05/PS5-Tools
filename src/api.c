#include "api.h"
#include "core/auth.h"
#include "core/changes.h"
#include "core/config.h"
#include "core/jobs.h"
#include "core/json.h"
#include "core/log.h"
#include "cloud/dests.h"
#include "features/backup.h"
#include "features/debuglog.h"
#include "features/discfix.h"
#include "features/files.h"
#include "features/framegen.h"
#include "features/lossless.h"
#include "features/lossless_convert.h"
#include "features/games.h"
#include "features/github.h"
#include "features/guard.h"
#include "features/ingame.h"
#include "features/moves.h"
#include "features/payloads.h"
#include "features/pkg.h"
#include "features/savedata.h"
#include "features/setup.h"
#include "features/tile.h"
#include "features/services.h"
#include "core/fspolicy.h"
#include "features/remote.h"
#include "platform/platform.h"
#include "toolbox/toolbox.h"

#include <arpa/inet.h>
#include <limits.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef PS5T_VERSION
#define PS5T_VERSION "0.0.0-dev"
#endif

static jval *body_json(http_ctx *c)
{
    jval *o = json_parse(c->body ? c->body : "", c->body_len);
    if (!o)
        http_error(c, 400, "error.bad_request");
    return o;
}

static void reply_job(http_ctx *c, int id)
{
    if (id == -2) {
        http_error(c, 400, "error.bad_request");
        return;
    }
    if (id < 0) {
        http_error(c, 503, "error.busy");
        return;
    }
    sbuf b;
    sb_init(&b);
    sb_printf(&b, "{\"ok\":true,\"job\":%d}", id);
    http_json(c, 202, &b);
    sb_free(&b);
}

static void reply_ok(http_ctx *c)
{
    sbuf b;
    sb_init(&b);
    sb_puts(&b, "{\"ok\":true}");
    http_json(c, 200, &b);
    sb_free(&b);
}

static void send_sbuf(http_ctx *c, sbuf *b)
{
    if (b->oom)
        http_error(c, 500, "error.out_of_memory");
    else
        http_json(c, 200, b);
    sb_free(b);
}

static void h_discover(http_ctx *c)
{
    sbuf b;
    sb_init(&b);
    remote_discover_json(&b, PS5T_VERSION);
    send_sbuf(c, &b);
}

static void h_remote_status(http_ctx *c)
{
    sbuf b;
    sb_init(&b);
    remote_status_json(&b);
    send_sbuf(c, &b);
}

static void h_remote_logout(http_ctx *c)
{
    if (remote_logout() != 0) {
        http_error(c, 500, "error.io");
        return;
    }
    h_remote_status(c);
}

static void h_remote_reauth(http_ctx *c)
{
    if (remote_reauth() != 0) {
        http_error(c, 409, "error.remote_off");
        return;
    }
    h_remote_status(c);
}

static void h_status(http_ctx *c)
{
    char running[PLAT_MAX_TITLES][16];
    int nr = plat_running_titles(running, PLAT_MAX_TITLES);
    ps5t_config cfg;
    config_get(&cfg);
    sbuf b;
    sb_init(&b);
    sb_puts(&b, "{\"ok\":true,\"version\":");
    sb_json_str(&b, PS5T_VERSION);
    sb_puts(&b, ",\"platform\":");
    sb_json_str(&b, plat_name());
    sb_printf(&b, ",\"console\":%s,\"elfldr\":%s,\"self_elf\":%s,\"discfix\":%s,\"language\":", plat_is_console() ? "true" : "false",
              payloads_elfldr_up() ? "true" : "false", fs_is_file(plat_self_elf()) ? "true" : "false",
              discfix_available() ? "true" : "false");
    sb_json_str(&b, cfg.language);
    sb_printf(&b, ",\"busy\":%d,\"running\":[", jobs_active(NULL));
    for (int i = 0; i < nr; i++) {
        if (i)
            sb_putc(&b, ',');
        sb_json_str(&b, running[i]);
    }
    sb_puts(&b, "],\"running_names\":[");
    for (int i = 0; i < nr; i++) {
        char name[128];
        titles_name(running[i], name, sizeof(name));
        if (i)
            sb_putc(&b, ',');
        sb_json_str(&b, name);
    }
    sb_puts(&b, "],\"cloud\":");
    cloud_status_json(&b);
    sb_puts(&b, ",\"github\":");
    github_status_json(&b);
    sb_puts(&b, ",\"toolbox\":");
    toolbox_status_json(&b);
    char user[64];
    auth_username(user, sizeof(user));
    sb_printf(&b, ",\"account\":{\"set\":%s,\"user\":", user[0] ? "true" : "false");
    sb_json_str(&b, user);
    sb_putc(&b, '}');
    sb_putc(&b, '}');
    http_json(c, 200, &b);
    sb_free(&b);
}

static void h_config_get(http_ctx *c)
{
    ps5t_config cfg;
    config_get(&cfg);
    sbuf b;
    sb_init(&b);
    config_to_json(&cfg, &b);
    http_json(c, 200, &b);
    sb_free(&b);
}

static void h_config_set(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    if (!auth_configured() &&
        (json_bool(o, "ftp_enabled", 0) || json_bool(o, "ssh_enabled", 0) || json_bool(o, "web_auth", 0))) {
        json_free(o);
        http_error(c, 400, "error.account_required");
        return;
    }
    char err[64] = "";
    int rc = config_apply_json(o, err, sizeof(err));
    json_free(o);
    if (rc != 0) {
        http_error(c, 400, err[0] ? err : "error.bad_request");
        return;
    }
    debuglog_apply();
    toolbox_reload();
    remote_reload();
    ps5t_config cfg;
    config_get(&cfg);
    if (cfg.web_auth && auth_configured() && !auth_session_valid(c->session)) {
        char tok[AUTH_TOKEN_LEN + 1], extra[256];
        auth_session_create(tok);
        snprintf(extra, sizeof(extra), "Set-Cookie: ps5t_session=%s; Path=/; HttpOnly; SameSite=Strict; Max-Age=%d\r\n"
                 "Cache-Control: no-store\r\n", tok, 7 * 24 * 3600);
        sbuf b;
        sb_init(&b);
        config_to_json(&cfg, &b);
        http_send(c, 200, "application/json; charset=utf-8", b.p, b.len, extra);
        sb_free(&b);
        return;
    }
    h_config_get(c);
}

static void h_jobs(http_ctx *c)
{
    char id[16] = "";
    http_query(c, "id", id, sizeof(id));
    sbuf b;
    sb_init(&b);
    long v = strtol(id, NULL, 10);
    jobs_to_json(&b, v > 0 && v <= INT_MAX ? (int)v : 0);
    http_json(c, 200, &b);
    sb_free(&b);
}

static void h_job_cancel(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    int id = (int)json_int(o, "id", 0, 0, INT_MAX);
    json_free(o);
    if (jobs_cancel(id) != 0)
        http_error(c, 404, "error.not_found");
    else
        reply_ok(c);
}

static void h_saves_scan(http_ctx *c)
{
    reply_job(c, saves_scan_submit());
}

static void h_cloud_status(http_ctx *c)
{
    sbuf b;
    sb_init(&b);
    cloud_status_json(&b);
    http_json(c, 200, &b);
    sb_free(&b);
}

static void h_cloud_recent(http_ctx *c)
{
    char n[8] = "";
    http_query(c, "limit", n, sizeof(n));
    long limit = strtol(n, NULL, 10);
    sbuf b;
    sb_init(&b);
    backup_recent_json(&b, limit > 0 && limit <= 40 ? (int)limit : 40);
    http_json(c, 200, &b);
    sb_free(&b);
}

static void h_cloud_link(http_ctx *c)
{
    reply_job(c, link_submit());
}

static void h_cloud_link_code(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    int id = link_code_submit(json_str(o, "code", ""));
    json_free(o);
    reply_job(c, id);
}

static void h_cloud_unlink(http_ctx *c)
{
    reply_job(c, unlink_submit());
}

static void h_cloud_backup(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    int id = backup_submit(json_str(o, "user", ""), json_str(o, "title", ""), json_bool(o, "force", 0));
    json_free(o);
    reply_job(c, id);
}

static void h_cloud_restore(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    int id = restore_submit_ex(json_str(o, "user", ""), json_str(o, "title", ""), json_str(o, "file_id", ""),
                               json_bool(o, "other_user", 0), json_str(o, "dest", ""));
    json_free(o);
    reply_job(c, id);
}

static void h_cloud_list(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    int id = cloud_list_submit(json_str(o, "user", ""), json_str(o, "title", ""), json_str(o, "dest", ""));
    json_free(o);
    reply_job(c, id);
}

static void h_cloud_delete(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    int id = cloud_delete_submit(json_str(o, "file_id", ""), json_str(o, "dest", ""));
    json_free(o);
    reply_job(c, id);
}

static void dests_reply(http_ctx *c)
{
    sbuf b;
    sb_init(&b);
    sb_puts(&b, "{\"destinations\":");
    dests_json(&b);
    sb_putc(&b, '}');
    http_json(c, 200, &b);
    sb_free(&b);
}

static void h_dests_get(http_ctx *c)
{
    dests_reply(c);
}

static void h_dests_put(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    char err[64] = "";
    int rc = dests_save(json_get(o, "destinations"), err, sizeof(err));
    json_free(o);
    if (rc != 0) {
        http_error(c, strcmp(err, "error.io") == 0 ? 500 : 400, err);
        return;
    }
    dests_reply(c);
}

static void h_dests_test(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    char err[64] = "";
    int id = dest_test_submit(o, err, sizeof(err));
    json_free(o);
    if (id == -2 && err[0]) {
        http_error(c, 400, err);
        return;
    }
    reply_job(c, id);
}

static void h_payloads(http_ctx *c)
{
    sbuf b;
    sb_init(&b);
    payloads_json(&b);
    http_json(c, 200, &b);
    sb_free(&b);
}

static void h_payloads_sources(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    char err[64] = "";
    int rc = payloads_set_sources(o, err, sizeof(err));
    json_free(o);
    if (rc != 0)
        http_error(c, 400, err);
    else
        h_payloads(c);
}

static void h_payloads_source(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    char err[64] = "";
    int rc = payloads_patch_source(o, err, sizeof(err));
    json_free(o);
    if (rc != 0)
        http_error(c, strcmp(err, "error.not_found") == 0 ? 404 : strcmp(err, "error.save_failed") == 0 ? 500 : 400, err);
    else
        h_payloads(c);
}

static void h_changes(http_ctx *c)
{
    char v[24] = "", boot[24] = "", w[16] = "";
    http_query(c, "since", v, sizeof(v));
    http_query(c, "boot", boot, sizeof(boot));
    http_query(c, "wait", w, sizeof(w));
    uint64_t since = strtoull(v, NULL, 10);
    long ms = w[0] ? strtol(w, NULL, 10) : CHANGES_WAIT_MS;
    if (ms < 0 || ms > CHANGES_WAIT_MS)
        ms = CHANGES_WAIT_MS;
    int same = !boot[0] || strcmp(boot, changes_boot()) == 0;
    int waited = 0;
    if (since && same && ms > 0 && since <= changes_seq() && changes_enter()) {
        waited = 1;
        changes_wait(since, ms, c->fd);
        changes_leave();
    }
    sbuf b;
    sb_init(&b);
    int jobs = 0;
    changes_topics_json(&b, same ? since : 0, &jobs);
    sb_printf(&b, ",\"waited\":%s", waited ? "true" : "false");
    if (jobs) {
        sb_puts(&b, ",\"jobs\":");
        jobs_to_json(&b, 0);
    }
    sb_putc(&b, '}');
    send_sbuf(c, &b);
}

static int g_power;

int api_power_action(void)
{
    return __atomic_load_n(&g_power, __ATOMIC_SEQ_CST);
}

static void *power_thread(void *arg)
{
    sleep_ms(1200);
    if (arg)
        for (int i = 0; i < 1800 && jobs_active(NULL); i++)
            sleep_ms(500);
    kill(getpid(), SIGTERM);
    return NULL;
}

static void power_later(http_ctx *c, int reboot)
{
    static int marker;
    int none = 0;
    if (!__atomic_compare_exchange_n(&g_power, &none, reboot ? 2 : 1, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        http_error(c, 409, "error.tasks_running");
        return;
    }
    if (thread_spawn(NULL, PS5T_STACK_SMALL, power_thread, reboot ? &marker : NULL) != 0) {
        __atomic_store_n(&g_power, 0, __ATOMIC_SEQ_CST);
        http_error(c, 500, "error.out_of_memory");
        return;
    }
    reply_ok(c);
}

static void *rest_thread(void *arg)
{
    (void)arg;
    sleep_ms(800);
    int rc = plat_rest();
    log_msg("system: rest mode requested (%d)", rc);
    __atomic_store_n(&g_power, 0, __ATOMIC_SEQ_CST);
    return NULL;
}

static void h_system_rest(http_ctx *c)
{
    int none = 0;
    if (jobs_active(NULL) || !__atomic_compare_exchange_n(&g_power, &none, 3, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        http_error(c, 409, "error.tasks_running");
        return;
    }
    if (thread_spawn(NULL, PS5T_STACK_SMALL, rest_thread, NULL) != 0) {
        __atomic_store_n(&g_power, 0, __ATOMIC_SEQ_CST);
        http_error(c, 500, "error.out_of_memory");
        return;
    }
    reply_ok(c);
}

static void h_system_reboot(http_ctx *c)
{
    if (jobs_active(NULL))
        http_error(c, 409, "error.tasks_running");
    else
        power_later(c, 1);
}

int api_restart_self(void)
{
    char err[64] = "";
    int none = 0;
    if (jobs_active(NULL) || api_power_action())
        return 1;
    if (payloads_restart_self(err, sizeof(err)) != 0)
        return -1;
    if (!__atomic_compare_exchange_n(&g_power, &none, 1, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
        return 1;
    if (thread_spawn(NULL, PS5T_STACK_SMALL, power_thread, NULL) != 0) {
        __atomic_store_n(&g_power, 0, __ATOMIC_SEQ_CST);
        return -1;
    }
    log_msg("payloads: restarting into the updated PS5-Tools");
    return 0;
}

static void h_system_restart(http_ctx *c)
{
    char err[64] = "";
    if (jobs_active(NULL) || api_power_action())
        http_error(c, 409, "error.tasks_running");
    else if (payloads_restart_self(err, sizeof(err)) != 0)
        http_error(c, 502, err);
    else
        power_later(c, 0);
}

static void h_rp_pin(http_ctx *c)
{
    uint32_t pin = 0;
    uint8_t account[8];
    const char *err = "error.rp_unavailable";
    if (plat_rp_pin(&pin, account, &err) != 0) {
        http_error(c, 503, err);
        return;
    }
    char acc[16];
    b64_encode(acc, account, sizeof(account));
    sbuf b;
    sb_init(&b);
    sb_printf(&b, "{\"ok\":true,\"pin\":\"%08u\",\"account\":", (unsigned)pin);
    sb_json_str(&b, acc);
    sb_puts(&b, ",\"expires_in\":300}");
    send_sbuf(c, &b);
}

static void h_rp_confirm(http_ctx *c)
{
    uint32_t status = 0, code = 0;
    int rc = plat_rp_confirm(&status, &code);
    const char *state = rc != 0 ? "unknown"
                        : status == PLAT_RP_PAIRED ? "paired"
                        : status == PLAT_RP_FAILED || status == PLAT_RP_ABORTED ? "failed"
                                                                                 : "waiting";
    sbuf b;
    sb_init(&b);
    sb_printf(&b, "{\"ok\":true,\"state\":\"%s\",\"code\":%u}", state, (unsigned)code);
    send_sbuf(c, &b);
}

static void h_payloads_check(http_ctx *c)
{
    reply_job(c, payloads_check_submit());
}

static void h_payloads_add(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    int id = payloads_add_submit(json_str(o, "link", ""), json_str(o, "file", ""));
    json_free(o);
    reply_job(c, id);
}

typedef int (*id_submit)(const char *);

static void with_id(http_ctx *c, id_submit fn)
{
    jval *o = body_json(c);
    if (!o)
        return;
    int id = fn(json_str(o, "id", ""));
    json_free(o);
    reply_job(c, id);
}

static void h_payloads_update(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    int id = payloads_update_submit(json_str(o, "id", ""), json_str(o, "version", ""));
    json_free(o);
    reply_job(c, id);
}

static void h_payloads_versions(http_ctx *c)
{
    with_id(c, payloads_versions_submit);
}

static void h_payloads_auto(http_ctx *c)
{
    reply_job(c, payloads_auto_submit());
}

static void h_payloads_reset(http_ctx *c)
{
    if (payloads_reset_sources() != 0)
        http_error(c, 500, "error.save_failed");
    else
        h_payloads(c);
}

static void h_github_link(http_ctx *c)
{
    reply_job(c, github_link_submit());
}

static void h_github_token(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    int id = github_token_submit(json_str(o, "token", ""));
    json_free(o);
    reply_job(c, id);
}

static void h_github_unlink(http_ctx *c)
{
    github_unlink();
    changes_bump(CH_GITHUB);
    reply_ok(c);
}

static void h_github_status(http_ctx *c)
{
    sbuf b;
    sb_init(&b);
    github_status_json(&b);
    http_json(c, 200, &b);
    sb_free(&b);
}

static void session_cookie(http_ctx *c, const char *token, int max_age)
{
    char extra[256];
    snprintf(extra, sizeof(extra), "Set-Cookie: ps5t_session=%s; Path=/; HttpOnly; SameSite=Strict; Max-Age=%d\r\n"
             "Cache-Control: no-store\r\n", token, max_age);
    http_send(c, 200, "application/json; charset=utf-8", "{\"ok\":true}", 11, extra);
}

static void h_auth_status(http_ctx *c)
{
    ps5t_config cfg;
    config_get(&cfg);
    char user[64];
    auth_username(user, sizeof(user));
    sbuf b;
    sb_init(&b);
    int required = cfg.web_auth && user[0];
    sb_printf(&b, "{\"set\":%s,\"required\":%s,\"session\":%s,\"user\":", user[0] ? "true" : "false",
              required ? "true" : "false", auth_session_valid(c->session) ? "true" : "false");
    sb_json_str(&b, required && !auth_session_valid(c->session) ? "" : user);
    sb_putc(&b, '}');
    http_json(c, 200, &b);
    sb_free(&b);
}

static void h_auth_login(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    int ok = auth_check_peer(json_str(o, "user", ""), json_str(o, "password", ""), c->peer);
    json_free(o);
    if (!ok) {
        sleep_ms(400);
        http_error(c, 401, "error.login_failed");
        return;
    }
    char tok[AUTH_TOKEN_LEN + 1];
    auth_session_create(tok);
    session_cookie(c, tok, 7 * 24 * 3600);
}

static void h_auth_logout(http_ctx *c)
{
    if (c->session[0])
        auth_session_revoke(c->session);
    session_cookie(c, "", 0);
}

static void h_auth_account(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    char user[64];
    auth_username(user, sizeof(user));
    if (user[0] && !auth_check_peer(user, json_str(o, "current", ""), c->peer)) {
        json_free(o);
        sleep_ms(400);
        http_error(c, 403, "error.wrong_password");
        return;
    }
    char err[64] = "";
    int rc = auth_set(json_str(o, "user", ""), json_str(o, "password", ""), err, sizeof(err));
    json_free(o);
    if (rc != 0) {
        http_error(c, 400, err);
        return;
    }
    toolbox_reload();
    changes_bump(CH_AUTH);
    char tok[AUTH_TOKEN_LEN + 1];
    auth_session_create(tok);
    session_cookie(c, tok, 7 * 24 * 3600);
}

static void h_auth_clear(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    char user[64];
    auth_username(user, sizeof(user));
    int ok = !user[0] || auth_check_peer(user, json_str(o, "current", ""), c->peer);
    json_free(o);
    if (!ok) {
        sleep_ms(400);
        http_error(c, 403, "error.wrong_password");
        return;
    }
    static const char off_json[] = "{\"ftp_enabled\":false,\"ssh_enabled\":false,\"web_auth\":false}";
    jval *off = json_parse(off_json, sizeof(off_json) - 1);
    char err[64];
    config_apply_json(off, err, sizeof(err));
    json_free(off);
    auth_clear();
    toolbox_reload();
    changes_bump(CH_AUTH);
    reply_ok(c);
}

static void h_toolbox(http_ctx *c)
{
    sbuf b;
    sb_init(&b);
    toolbox_status_json(&b);
    http_json(c, 200, &b);
    sb_free(&b);
}

static void h_payloads_apply(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    int id = payloads_apply_submit(json_str(o, "id", ""), json_bool(o, "confirm", 0));
    json_free(o);
    reply_job(c, id);
}

static void h_payloads_rollback(http_ctx *c)
{
    with_id(c, payloads_rollback_submit);
}

static void h_payloads_load(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    int id = payloads_load_submit_ex(json_str(o, "id", ""), json_bool(o, "force", 0));
    json_free(o);
    reply_job(c, id);
}

static void h_payloads_processes(http_ctx *c)
{
    sbuf b;
    sb_init(&b);
    payloads_processes_json(&b);
    http_json(c, 200, &b);
    sb_free(&b);
}

static void h_payloads_stop(http_ctx *c)
{
    with_id(c, payloads_stop_submit);
}

static void h_payloads_config_get(http_ctx *c)
{
    char id[64] = "", err[64] = "";
    http_query(c, "id", id, sizeof(id));
    sbuf b;
    sb_init(&b);
    if (payloads_config_json(id, &b, err, sizeof(err)) != 0)
        http_error(c, strcmp(err, "error.not_found") == 0 ? 404 : 400, err);
    else
        http_json(c, 200, &b);
    sb_free(&b);
}

static void h_payloads_config_set(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    char err[64] = "";
    int id = payloads_config_submit(json_str(o, "id", ""), json_get(o, "values"), err, sizeof(err));
    json_free(o);
    if (id == -2)
        http_error(c, 400, err);
    else
        reply_job(c, id);
}

static void h_autoload(http_ctx *c)
{
    sbuf b;
    sb_init(&b);
    autoload_status_json(&b);
    http_json(c, 200, &b);
    sb_free(&b);
}

static void h_autoload_preview(http_ctx *c)
{
    sbuf b;
    sb_init(&b);
    autoload_preview(&b);
    http_json(c, 200, &b);
    sb_free(&b);
}

static void h_autoload_setup(http_ctx *c)
{
    jval *o = json_parse(c->body ? c->body : "", c->body_len);
    int id = autoload_setup_submit(json_bool(o, "confirm", 0));
    json_free(o);
    reply_job(c, id);
}

static void h_autoload_toggle(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    int id = autoload_toggle_submit(json_str(o, "id", ""), json_bool(o, "on", 0), json_bool(o, "confirm", 0));
    json_free(o);
    reply_job(c, id);
}

static void h_setup(http_ctx *c)
{
    sbuf b;
    sb_init(&b);
    setup_json(&b);
    send_sbuf(c, &b);
}

static void h_setup_apply(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    int id = setup_apply_submit(o);
    json_free(o);
    reply_job(c, id);
}

static void h_guard(http_ctx *c)
{
    sbuf b;
    sb_init(&b);
    guard_json(&b);
    send_sbuf(c, &b);
}

static void h_guard_action(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    int id = guard_action_submit(json_str(o, "action", ""));
    json_free(o);
    reply_job(c, id);
}

static void h_autoload_self(http_ctx *c)
{
    reply_job(c, autoload_self_submit());
}

static void h_icon(http_ctx *c)
{
    char title[SAVE_TITLE_MAX] = "", path[PS5T_PATH_MAX];
    http_query(c, "title", title, sizeof(title));
    char *data = NULL;
    size_t len = 0;
    if (titles_icon_path(title, path, sizeof(path)) != 0 || fs_read_all(path, &data, &len, 4 << 20) != 0) {
        http_error(c, 404, "error.not_found");
        return;
    }
    http_send(c, 200, "image/png", data, len, "Cache-Control: max-age=86400\r\n");
    free(data);
}

static void h_games_scan(http_ctx *c)
{
    reply_job(c, games_scan_submit());
}

static void h_games_uninstall(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    int id = games_uninstall_submit(json_str(o, "title", ""));
    json_free(o);
    reply_job(c, id);
}

static void h_ingame(http_ctx *c)
{
    sbuf b;
    sb_init(&b);
    ingame_json(&b);
    send_sbuf(c, &b);
}

static void h_ingame_set(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    int rc = ingame_apply(o);
    json_free(o);
    if (rc == 0)
        h_ingame(c);
    else
        http_error(c, rc == -1 ? 400 : 500, rc == -1 ? "error.bad_request" : "error.save_failed");
}

static void h_framegen(http_ctx *c)
{
    char title[16] = "";
    if (http_query(c, "title", title, sizeof(title)) == 0 && !is_title_id(title)) {
        http_error(c, 400, "error.bad_request");
        return;
    }
    sbuf b;
    sb_init(&b);
    if (framegen_json(title, &b) == 0 && title[0]) {
        sb_free(&b);
        http_error(c, 404, "error.framegen_unsupported");
        return;
    }
    send_sbuf(c, &b);
}

static void framegen_submit(http_ctx *c, int (*fn)(const char *, const char *))
{
    jval *o = body_json(c);
    if (!o)
        return;
    int id = fn(json_str(o, "title", ""), json_str(o, "id", ""));
    json_free(o);
    reply_job(c, id);
}

static void h_framegen_start(http_ctx *c)
{
    framegen_submit(c, framegen_start_submit);
}

static void h_framegen_stop(http_ctx *c)
{
    framegen_submit(c, framegen_stop_submit);
}

static void h_lossless_convert(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    int id = lossless_convert_submit(json_str(o, "model", ""), (int)json_int(o, "flow", 0, 0, 100));
    json_free(o);
    reply_job(c, id);
}

static void h_log(http_ctx *c)
{
    sbuf b;
    sb_init(&b);
    log_dump_json(&b);
    http_json(c, 200, &b);
    sb_free(&b);
}

static void h_debug(http_ctx *c)
{
    sbuf b;
    sb_init(&b);
    debuglog_json(&b);
    http_json(c, 200, &b);
    sb_free(&b);
}

static void h_debug_clear(http_ctx *c)
{
    if (debuglog_clear() != 0) {
        http_error(c, 500, "error.save_failed");
        return;
    }
    h_debug(c);
}

static void h_tile(http_ctx *c)
{
    sbuf b;
    sb_init(&b);
    tile_status_json(&b);
    send_sbuf(c, &b);
}

static void h_discfix(http_ctx *c)
{
    sbuf b;
    sb_init(&b);
    if (!discfix_available()) {
        sb_puts(&b, "{\"available\":false}");
        send_sbuf(c, &b);
        return;
    }
    char ip[24];
    if (http_query(c, "ps5_ip", ip, sizeof(ip)) == 0 && ip[0]) {
        sbuf ni;
        sb_init(&ni);
        char err[64];
        if (discfix_netinfo(ip, &ni, err, sizeof(err)) == 0) {
            sb_puts(&b, "{\"available\":true,\"netinfo\":");
            sb_putn(&b, ni.p, ni.len);
            sb_putc(&b, '}');
        } else {
            sb_puts(&b, "{\"available\":true,\"error\":");
            sb_json_str(&b, err);
            sb_putc(&b, '}');
        }
        sb_free(&ni);
    } else {
        sb_puts(&b, "{\"available\":true}");
    }
    send_sbuf(c, &b);
}

static void h_discfix_run(http_ctx *c)
{
    jval *o = body_json(c);
    if (!o)
        return;
    int id = discfix_run_submit(json_str(o, "ps5_ip", ""), json_str(o, "mac", ""),
                                json_str(o, "firmware", ""));
    json_free(o);
    reply_job(c, id);
}

static void reply_tile(http_ctx *c, int id)
{
    if (id == TILE_BUSY)
        http_error(c, 409, "error.tile_busy");
    else
        reply_job(c, id);
}

static void h_tile_install(http_ctx *c)
{
    reply_tile(c, tile_install_submit());
}

static void h_tile_remove(http_ctx *c)
{
    reply_tile(c, tile_remove_submit());
}

static const http_route g_routes[] = {
    {"GET", "/api/status", h_status},
    {"GET", "/api/config", h_config_get},
    {"POST", "/api/config", h_config_set},
    {"GET", "/api/jobs", h_jobs},
    {"GET", "/api/changes", h_changes},
    {"POST", "/api/jobs/cancel", h_job_cancel},
    {"POST", "/api/saves/scan", h_saves_scan},
    {"GET", "/api/cloud/status", h_cloud_status},
    {"GET", "/api/cloud/recent", h_cloud_recent},
    {"POST", "/api/cloud/link", h_cloud_link},
    {"POST", "/api/cloud/link-code", h_cloud_link_code},
    {"POST", "/api/cloud/unlink", h_cloud_unlink},
    {"POST", "/api/cloud/backup", h_cloud_backup},
    {"POST", "/api/cloud/restore", h_cloud_restore},
    {"POST", "/api/cloud/list", h_cloud_list},
    {"POST", "/api/cloud/delete", h_cloud_delete},
    {"GET", "/api/backup/destinations", h_dests_get},
    {"POST", "/api/backup/destinations", h_dests_put},
    {"POST", "/api/backup/destinations/test", h_dests_test},
    {"GET", "/api/payloads", h_payloads},
    {"POST", "/api/payloads/sources", h_payloads_sources},
    {"POST", "/api/payloads/source", h_payloads_source},
    {"POST", "/api/payloads/add", h_payloads_add},
    {"POST", "/api/payloads/check", h_payloads_check},
    {"POST", "/api/payloads/update", h_payloads_update},
    {"POST", "/api/payloads/versions", h_payloads_versions},
    {"POST", "/api/payloads/auto", h_payloads_auto},
    {"POST", "/api/payloads/reset", h_payloads_reset},
    {"GET", "/api/github", h_github_status},
    {"POST", "/api/github/link", h_github_link},
    {"POST", "/api/github/token", h_github_token},
    {"POST", "/api/github/unlink", h_github_unlink},
    {"GET", "/api/discover", h_discover},
    {"GET", "/api/remote", h_remote_status},
    {"POST", "/api/remote/logout", h_remote_logout},
    {"POST", "/api/remote/reauth", h_remote_reauth},
    {"GET", "/api/auth", h_auth_status},
    {"POST", "/api/auth/login", h_auth_login},
    {"POST", "/api/auth/logout", h_auth_logout},
    {"POST", "/api/auth/account", h_auth_account},
    {"POST", "/api/auth/clear", h_auth_clear},
    {"GET", "/api/toolbox", h_toolbox},
    {"POST", "/api/system/reboot", h_system_reboot},
    {"POST", "/api/system/rest", h_system_rest},
    {"POST", "/api/system/restart", h_system_restart},
    {"POST", "/api/remoteplay/pin", h_rp_pin},
    {"GET", "/api/remoteplay/confirm", h_rp_confirm},
    {"GET", "/api/system/tile", h_tile},
    {"POST", "/api/system/tile", h_tile_install},
    {"DELETE", "/api/system/tile", h_tile_remove},
    {"GET", "/api/discfix", h_discfix},
    {"POST", "/api/discfix/run", h_discfix_run},
    {"GET", "/api/fs/places", h_fs_places},
    {"GET", "/api/fs/list", h_fs_list},
    {"GET", "/api/fs/stat", h_fs_stat},
    {"GET", "/api/fs/read", h_fs_read},
    {"GET", "/api/fs/archive", h_fs_archive},
    {"POST", "/api/fs/write", h_fs_write},
    {"POST", "/api/fs/mkdir", h_fs_mkdir},
    {"POST", "/api/fs/rename", h_fs_rename},
    {"POST", "/api/fs/delete", h_fs_delete},
    {"POST", "/api/fs/copy", h_fs_copy},
    {"POST", "/api/fs/move", h_fs_move},
    {"POST", "/api/fs/extract", h_fs_extract},
    {"POST", "/api/fs/compress", h_fs_compress},
    {"POST", "/api/fs/sendelf", h_fs_sendelf},
    {"POST", "/api/payloads/rollback", h_payloads_rollback},
    {"POST", "/api/payloads/apply", h_payloads_apply},
    {"POST", "/api/payloads/load", h_payloads_load},
    {"GET", "/api/payloads/processes", h_payloads_processes},
    {"POST", "/api/payloads/stop", h_payloads_stop},
    {"GET", "/api/payloads/config", h_payloads_config_get},
    {"POST", "/api/payloads/config", h_payloads_config_set},
    {"GET", "/api/autoload", h_autoload},
    {"GET", "/api/autoload/preview", h_autoload_preview},
    {"POST", "/api/autoload/setup", h_autoload_setup},
    {"POST", "/api/autoload/self", h_autoload_self},
    {"POST", "/api/autoload/toggle", h_autoload_toggle},
    {"GET", "/api/setup", h_setup},
    {"POST", "/api/setup", h_setup_apply},
    {"GET", "/api/guard", h_guard},
    {"POST", "/api/guard", h_guard_action},
    {"POST", "/api/games/scan", h_games_scan},
    {"POST", "/api/games/uninstall", h_games_uninstall},
    {"POST", "/api/pkg/open", h_pkg_open},
    {"GET", "/api/pkg/info", h_pkg_info},
    {"GET", "/api/pkg/icon", h_pkg_icon},
    {"GET", "/api/pkg/want", h_pkg_want},
    {"POST", "/api/pkg/install", h_pkg_install},
    {"POST", "/api/pkg/close", h_pkg_close},
    {"POST", "/api/pc/hello", h_pc_hello},
    {"GET", "/api/pc/poll", h_pc_poll},
    {"POST", "/api/pc/report", h_pc_report},
    {"GET", "/api/pc/list", h_pc_list},
    {"POST", "/api/games/store", h_move_store},
    {"POST", "/api/games/fetch", h_move_fetch},
    {"GET", "/api/framegen", h_framegen},
    {"POST", "/api/framegen/start", h_framegen_start},
    {"POST", "/api/framegen/stop", h_framegen_stop},
    {"GET", "/api/lossless", h_lossless_get},
    {"POST", "/api/lossless/import", h_lossless_import},
    {"POST", "/api/lossless/convert", h_lossless_convert},
    {"DELETE", "/api/lossless", h_lossless_delete},
    {"GET", "/api/ingame", h_ingame},
    {"POST", "/api/ingame", h_ingame_set},
    {"GET", "/api/icon", h_icon},
    {"GET", "/api/log", h_log},
    {"GET", "/api/debug", h_debug},
    {"DELETE", "/api/debug", h_debug_clear},
};

const http_route *api_routes(int *n)
{
    fsp_set_busy_hook(saves_title_busy);
    *n = (int)(sizeof(g_routes) / sizeof(g_routes[0]));
    return g_routes;
}

static int tunnel_connect(int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    struct timeval tv = {3, 0};
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if (connect(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
        close(fd);
        return -1;
    }
    struct timeval none = {0, 0};
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &none, sizeof(none));
    return fd;
}

static void h_tunnel(http_ctx *c)
{
    char v[16];
    int port = http_query(c, "port", v, sizeof(v)) == 0 ? atoi(v) : 0;
    if (!c->has_csrf_header) {
        http_error(c, 403, "error.forbidden");
        return;
    }
    if (port <= 0 || port > 65535 || !services_tunnel_allowed(port)) {
        http_error(c, 404, "error.not_found");
        return;
    }
    int up = tunnel_connect(port);
    if (up < 0) {
        http_error(c, 502, "error.server_unreachable");
        return;
    }
    int rc = http_tunnel(c, up);
    if (rc == -1)
        http_error(c, 503, "error.busy");
    if (rc != 0)
        close(up);
}

static const http_route g_streams[] = {
    {"GET", "/api/tunnel", h_tunnel},
    {"GET", "/api/fs/download", h_fs_download},
    {"GET", "/api/debug/export", h_debug_export},
    {"PUT", "/api/fs/upload", h_fs_upload},
    {"POST", "/api/fs/upload", h_fs_upload},
    {"PUT", "/api/lossless", h_lossless_put},
    {"PUT", "/api/pkg/give", h_pkg_give},
    {"GET", PKG_FILE_PREFIX, h_pkg_file},
    {"HEAD", PKG_FILE_PREFIX, h_pkg_file},
};

const http_route *api_streams(int *n)
{
    *n = (int)(sizeof(g_streams) / sizeof(g_streams[0]));
    return g_streams;
}

static volatile int g_api_ready;

void api_set_ready(void)
{
    __atomic_store_n(&g_api_ready, 1, __ATOMIC_RELEASE);
}

int api_guard(http_ctx *c)
{
    for (int i = 0; i < 600 && !__atomic_load_n(&g_api_ready, __ATOMIC_ACQUIRE); i++)
        sleep_ms(50);
    if (strcmp(c->path, "/api/auth") == 0 || strcmp(c->path, "/api/auth/login") == 0 || strcmp(c->path, "/api/discover") == 0 || strncmp(c->path, PKG_FILE_PREFIX, strlen(PKG_FILE_PREFIX)) == 0)
        return 0;
    ps5t_config cfg;
    config_get(&cfg);
    if (!cfg.web_auth || !auth_configured() || auth_session_valid(c->session))
        return 0;
    http_error(c, 401, "error.login_required");
    return 1;
}
