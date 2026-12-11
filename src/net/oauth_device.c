#include "oauth_device.h"
#include "https.h"

#include <string.h>

void oauth_map_error(const char *e, char *err, size_t cap)
{
    if (!e)
        str_copy(err, cap, "error.network");
    else if (strcmp(e, "access_denied") == 0)
        str_copy(err, cap, "error.link_denied");
    else if (strcmp(e, "expired_token") == 0)
        str_copy(err, cap, "error.link_expired");
    else if (strcmp(e, "invalid_client") == 0 || strcmp(e, "unauthorized_client") == 0 ||
             strcmp(e, "device_flow_disabled") == 0 || strcmp(e, "incorrect_client_credentials") == 0)
        str_copy(err, cap, "error.invalid_client");
    else if (strcmp(e, "invalid_grant") == 0 || strcmp(e, "bad_refresh_token") == 0)
        str_copy(err, cap, "error.relink_required");
    else
        str_copy(err, cap, "error.oauth");
}

int oauth_device_begin(const char *url, const char *form, const char *default_verify, cloud_link_info *info,
                       char *err, size_t cap)
{
    https_resp rs;
    https_resp_init(&rs);
    int rc = https_post_form(url, form, &rs);
    jval *o = rc == 0 ? json_parse(rs.body.p, rs.body.len) : NULL;
    if (rc != 0 || rs.status != 200 || !o || json_str(o, "error", NULL)) {
        oauth_map_error(o ? json_str(o, "error", "x") : NULL, err, cap);
        json_free(o);
        https_resp_free(&rs);
        return -1;
    }
    memset(info, 0, sizeof(*info));
    str_copy(info->device_code, sizeof(info->device_code), json_str(o, "device_code", ""));
    str_copy(info->user_code, sizeof(info->user_code), json_str(o, "user_code", ""));
    const char *vu = json_str(o, "verification_url", NULL);
    if (!vu)
        vu = json_str(o, "verification_uri", default_verify);
    str_copy(info->verification_url, sizeof(info->verification_url), vu);
    info->interval = (int)json_int(o, "interval", 5, 1, 3600);
    info->expires_in = (int)json_int(o, "expires_in", 900, 1, 86400);
    if (info->interval < 1)
        info->interval = 5;
    json_free(o);
    https_resp_free(&rs);
    if (!info->device_code[0] || !info->user_code[0]) {
        str_copy(err, cap, "error.oauth");
        return -1;
    }
    return 0;
}

link_result oauth_device_poll(const char *url, const char *form, jval **token, char *err, size_t cap)
{
    *token = NULL;
    https_resp rs;
    https_resp_init(&rs);
    int rc = https_post_form(url, form, &rs);
    if (rc != 0) {
        https_resp_free(&rs);
        return LINK_PENDING;
    }
    jval *o = json_parse(rs.body.p, rs.body.len);
    int status = rs.status;
    https_resp_free(&rs);
    if (status == 200 && o && json_str(o, "access_token", "")[0]) {
        *token = o;
        return LINK_DONE;
    }
    const char *e = o ? json_str(o, "error", "") : "";
    link_result res;
    if (strcmp(e, "authorization_pending") == 0 || status == 428) {
        res = LINK_PENDING;
    } else if (strcmp(e, "slow_down") == 0) {
        res = LINK_SLOW_DOWN;
    } else {
        oauth_map_error(o ? e : NULL, err, cap);
        res = LINK_FAILED;
    }
    json_free(o);
    return res;
}

int oauth_device_run(job *j, link_state *st, link_begin_fn begin, link_poll_fn poll, char *err, size_t cap)
{
    cloud_link_info info;
    if (begin(&info, err, cap) != 0)
        return -1;
    int64_t expires = now_unix() + info.expires_in;
    pthread_mutex_lock(&st->lock);
    st->info = info;
    st->expires = expires;
    st->active = 1;
    pthread_mutex_unlock(&st->lock);
    job_progress(j, -1, "job.waiting_approval", info.user_code);
    int interval = info.interval;
    link_result r = LINK_PENDING;
    while (!job_cancelled(j) && now_unix() < expires) {
        for (int s = 0; s < interval * 4 && !job_cancelled(j); s++)
            sleep_ms(250);
        if (job_cancelled(j))
            break;
        r = poll(&info, err, cap);
        if (r == LINK_SLOW_DOWN)
            interval += 5;
        if (r == LINK_DONE || r == LINK_FAILED)
            break;
    }
    pthread_mutex_lock(&st->lock);
    st->active = 0;
    memset(&st->info, 0, sizeof(st->info));
    pthread_mutex_unlock(&st->lock);
    if (r == LINK_DONE)
        return 0;
    if (job_cancelled(j))
        str_copy(err, cap, "error.cancelled");
    else if (r != LINK_FAILED)
        str_copy(err, cap, "error.link_expired");
    return -1;
}

void link_state_json(link_state *st, sbuf *b)
{
    pthread_mutex_lock(&st->lock);
    if (st->active) {
        sb_puts(b, "{\"user_code\":");
        sb_json_str(b, st->info.user_code);
        sb_puts(b, ",\"verification_url\":");
        sb_json_str(b, st->info.verification_url);
        sb_printf(b, ",\"expires\":%lld}", (long long)st->expires);
    } else {
        sb_puts(b, "null");
    }
    pthread_mutex_unlock(&st->lock);
}
