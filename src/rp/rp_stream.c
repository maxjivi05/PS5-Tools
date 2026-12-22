#include "rp_stream.h"
#include "rp.h"
#include "rp_av.h"
#include "rp_crypt.h"
#include "rp_net.h"
#include "rp_proto.h"
#include "rp_takion.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define EARLY_MAX 256
#define DEAD_MS 15000
#define HEARTBEAT_MS 1000
#define CONGESTION_MS 200
#define STATE_MS 200
#define IDR_GAP_MS 500
#define HANDSHAKE_MS 10000
#define HIST_QUEUE 32

struct rp_stream {
    rp_ctrl ctrl;
    rp_takion tk;
    rp_av *av;
    rp_stream_cb cb;
    rp_stream_cfg cfg;
    pthread_t net_thread;
    pthread_t ctrl_thread;
    int threads;
    atomic_int running;
    int have_bang;
    int have_info;
    int ended;
    rp_msg bang;
    rp_msg info;
    uint8_t *early[EARLY_MAX];
    size_t early_len[EARLY_MAX];
    int nearly;
    int last_index;
    pthread_mutex_t pad_lock;
    rp_pad pad;
    rp_pad pad_prev;
    rp_pad pad_sent;
    rp_history history;
    uint8_t queue[HIST_QUEUE][RP_HISTORY_KEEP * RP_EVENT_MAX];
    size_t queue_len[HIST_QUEUE];
    uint8_t queue_count[HIST_QUEUE];
    int queue_head;
    int queue_n;
    uint8_t hist_payload[RP_HISTORY_KEEP * RP_EVENT_MAX];
    size_t hist_len;
    uint8_t hist_count;
    int hist_tail;
    long long hist_at;
    uint16_t state_seq;
    uint16_t hist_seq;
    long long last_idr;
    atomic_uint frames;
    atomic_uint lost;
    char reason[96];
};

static const int tail_ms[4] = {20, 50, 100, 200};

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void notify(rp_stream *s, int state, const char *detail)
{
    if (s->cb.state)
        s->cb.state(s->cb.user, state, detail ? detail : "");
}

static void on_data(void *user, uint16_t channel, uint8_t type, const uint8_t *data, size_t n)
{
    rp_stream *s = user;
    (void)channel;
    if (type == RP_DATA_RUMBLE) {
        uint8_t l, r;
        if (s->cb.rumble && rp_data_rumble(data, n, &l, &r) == 0)
            s->cb.rumble(s->cb.user, l, r);
        return;
    }
    if (type == RP_DATA_TRIGGERS) {
        rp_triggers t;
        if (s->cb.triggers && rp_data_triggers(data, n, &t) == 0)
            s->cb.triggers(s->cb.user, &t);
        return;
    }
    if (type != RP_DATA_PROTOBUF)
        return;
    rp_msg m;
    if (rp_msg_parse(data, n, &m) != 0)
        return;
    if (m.type == RP_MSG_BANG) {
        s->bang = m;
        s->have_bang = 1;
    } else if (m.type == RP_MSG_STREAMINFO) {
        s->info = m;
        s->have_info = 1;
    } else if (m.type == RP_MSG_DISCONNECT) {
        snprintf(s->reason, sizeof(s->reason), "%s", m.reason);
        s->ended = 1;
    }
}

static void on_lost(void *user, uint16_t from, uint16_t to);

static int cancelled(const rp_stream *s)
{
    return s->cb.cancelled && s->cb.cancelled(s->cb.user);
}

static void on_video(void *user, const uint8_t *frame, size_t n, int keyframe, int stream_index, uint16_t frame_index)
{
    rp_stream *s = user;
    if (!s->cb.video || stream_index < 0 || stream_index >= s->info.nres)
        return;
    if (stream_index != s->last_index) {
        const rp_resolution *r = &s->info.res[stream_index];
        if (r->header_len && s->cb.video(s->cb.user, r->header, r->header_len, 1) != 0) {
            on_lost(s, frame_index, frame_index);
            return;
        }
        s->last_index = stream_index;
    }
    atomic_fetch_add(&s->frames, 1);
    if (s->cb.video(s->cb.user, frame, n, keyframe) != 0)
        on_lost(s, frame_index, frame_index);
}

static void on_audio(void *user, const uint8_t *data, size_t n, int haptics)
{
    rp_stream *s = user;
    if (haptics) {
        if (s->cb.haptics)
            s->cb.haptics(s->cb.user, data, n);
    } else if (s->cb.audio) {
        s->cb.audio(s->cb.user, data, n);
    }
}

static void on_lost(void *user, uint16_t from, uint16_t to)
{
    rp_stream *s = user;
    atomic_fetch_add(&s->lost, 1);
    uint8_t msg[64];
    size_t n = rp_msg_corrupt(msg, sizeof(msg), from, to);
    if (n)
        rp_takion_send_data(&s->tk, 2, msg, n);
    long long now = now_ms();
    if (now - s->last_idr >= IDR_GAP_MS) {
        s->last_idr = now;
        n = rp_msg_simple(msg, sizeof(msg), RP_MSG_IDRREQUEST);
        if (n)
            rp_takion_send_data(&s->tk, 2, msg, n);
    }
}

static size_t av_header_len(const uint8_t *pkt, size_t n)
{
    int video = (pkt[0] & 0xf) == RP_TK_VIDEO;
    size_t p = 1 + 0x11 + (video ? 3 : 1) + ((pkt[0] >> 4) & 1 ? 3 : 0) + (video ? 0 : 1);
    return p <= n ? p : 0;
}

static void handle_av(rp_stream *s, uint8_t *pkt, size_t n)
{
    uint64_t kp;
    if (rp_takion_verify(&s->tk, pkt, n, &kp) != RP_OK)
        return;
    size_t h = av_header_len(pkt, n);
    if (!h)
        return;
    rp_gk_apply(&s->tk.gk_remote, kp + 16, pkt + h, n - h);
    if (s->av)
        rp_av_packet(s->av, pkt, n, (uint64_t)now_ms());
}

static void handle(rp_stream *s, uint8_t *pkt, size_t n)
{
    if (n < 1)
        return;
    int kind = pkt[0] & 0xf;
    if (kind == RP_TK_CONTROL) {
        uint64_t kp;
        if (s->tk.crypt_on && rp_takion_verify(&s->tk, pkt, n, &kp) != RP_OK)
            return;
        rp_takion_control(&s->tk, pkt, n, on_data, s);
    } else if (kind == RP_TK_VIDEO || kind == RP_TK_AUDIO) {
        if (!s->tk.crypt_on) {
            if (s->nearly < EARLY_MAX && (s->early[s->nearly] = malloc(n))) {
                memcpy(s->early[s->nearly], pkt, n);
                s->early_len[s->nearly++] = n;
            }
            return;
        }
        handle_av(s, pkt, n);
    }
}

static int pump_until(rp_stream *s, int *flag, int timeout_ms)
{
    long long deadline = now_ms() + timeout_ms;
    uint8_t buf[RP_TK_PKT];
    while (!*flag && !s->ended) {
        long long left = deadline - now_ms();
        if (left <= 0 || cancelled(s))
            return RP_E_TIMEOUT;
        int n = rp_takion_recv(&s->tk, buf, sizeof(buf), left < 50 ? (int)left : 50);
        if (n > 0)
            handle(s, buf, (size_t)n);
        else if (n != RP_E_TIMEOUT)
            return n;
        rp_takion_resend(&s->tk);
    }
    return s->ended ? RP_E_REFUSED : RP_OK;
}

static void build_launch(const rp_stream *s, const uint8_t hk[16], char *out, size_t cap)
{
    char hkb[32];
    rp_b64_encode(hk, 16, hkb);
    const char *codec = s->cfg.codec == RP_CODEC_H264 ? "avc" : "hevc";
    const char *range = s->cfg.codec == RP_CODEC_HEVC_HDR ? "HDR" : "SDR";
    snprintf(out, cap,
             "{\"sessionId\":\"sessionId4321\",\"streamResolutions\":[{\"resolution\":{\"width\":%d,\"height\":%d},\"maxFps\":%d,\"score\":10}],"
             "\"network\":{\"bwKbpsSent\":%d,\"bwLoss\":0.001000,\"mtu\":%d,\"rtt\":1,\"ports\":[53,2053]},\"slotId\":1,"
             "\"appSpecification\":{\"minFps\":30,\"minBandwidth\":0,\"extTitleId\":\"ps3\",\"version\":1,\"timeLimit\":1,\"startTimeout\":100,"
             "\"afkTimeout\":100,\"afkTimeoutDisconnect\":100},\"konan\":{\"ps3AccessToken\":\"accessToken\",\"ps3RefreshToken\":\"refreshToken\"},"
             "\"requestGameSpecification\":{\"model\":\"bravia_tv\",\"platform\":\"android\",\"audioChannels\":\"5.1\",\"language\":\"sp\","
             "\"acceptButton\":\"X\",\"connectedControllers\":[\"xinput\",\"ds3\",\"ds4\"],\"yuvCoefficient\":\"bt601\",\"videoEncoderProfile\":\"hw4.1\","
             "\"audioEncoderProfile\":\"audio1\",\"adaptiveStreamMode\": \"resize\"},\"userProfile\":{\"onlineId\":\"psnId\",\"npId\":\"npId\","
             "\"region\":\"US\",\"languagesUsed\":[\"en\",\"jp\"]},\"videoCodec\":\"%s\",\"dynamicRange\":\"%s\",\"handshakeKey\":\"%s\"}",
             s->cfg.width, s->cfg.height, s->cfg.fps, s->cfg.bitrate_kbps, s->cfg.mtu, codec, range, hkb);
}

static void send_pad(rp_stream *s, long long now, long long *last_state)
{
    pthread_mutex_lock(&s->pad_lock);
    rp_pad pad = s->pad;
    int fresh = s->queue_n > 0;
    if (fresh) {
        int i = s->queue_head;
        memcpy(s->hist_payload, s->queue[i], s->queue_len[i]);
        s->hist_len = s->queue_len[i];
        s->hist_count = s->queue_count[i];
        s->queue_head = (i + 1) % HIST_QUEUE;
        s->queue_n--;
    }
    pthread_mutex_unlock(&s->pad_lock);
    if (fresh) {
        s->hist_tail = 0;
        s->hist_at = now;
        rp_takion_send_feedback(&s->tk, RP_TK_HISTORY, s->hist_seq++, s->hist_count, s->hist_payload, s->hist_len);
    } else if (s->hist_len && s->hist_tail < 4 && now - s->hist_at >= tail_ms[s->hist_tail]) {
        s->hist_tail++;
        rp_takion_send_feedback(&s->tk, RP_TK_HISTORY, s->hist_seq++, s->hist_count, s->hist_payload, s->hist_len);
    }
    int sticks = pad.lx != s->pad_sent.lx || pad.ly != s->pad_sent.ly || pad.rx != s->pad_sent.rx || pad.ry != s->pad_sent.ry;
    s->pad_sent = pad;
    if (sticks || now - *last_state >= STATE_MS) {
        uint8_t st[RP_STATE_SIZE];
        rp_state_format(&pad, st);
        rp_takion_send_feedback(&s->tk, RP_TK_STATE, s->state_seq++, 0, st, sizeof(st));
        *last_state = now;
    }
}

static void *net_main(void *arg)
{
    rp_stream *s = arg;
    uint8_t buf[RP_TK_PKT];
    long long hb = now_ms(), cg = hb, st = hb;
    s->tk.last_rx = hb;
    while (atomic_load(&s->running) && !s->ended) {
        int n = rp_takion_recv(&s->tk, buf, sizeof(buf), 10);
        if (n > 0)
            handle(s, buf, (size_t)n);
        else if (n != RP_E_TIMEOUT)
            break;
        long long now = now_ms();
        rp_takion_resend(&s->tk);
        if (s->av)
            rp_av_tick(s->av, (uint64_t)now);
        if (now - hb >= HEARTBEAT_MS) {
            uint8_t m[8];
            size_t k = rp_msg_simple(m, sizeof(m), RP_MSG_HEARTBEAT);
            rp_takion_send_data(&s->tk, 1, m, k);
            hb = now;
        }
        if (now - cg >= CONGESTION_MS) {
            uint16_t rx = 0, lost = 0;
            if (s->av)
                rp_av_counts(s->av, &rx, &lost);
            rp_takion_send_congestion(&s->tk, rx, lost);
            cg = now;
        }
        send_pad(s, now, &st);
        if (now - s->tk.last_rx > DEAD_MS) {
            snprintf(s->reason, sizeof(s->reason), "timeout");
            break;
        }
    }
    int was_running = atomic_exchange(&s->running, 0);
    if (was_running)
        notify(s, s->ended ? RP_STREAM_ENDED : RP_STREAM_FAILED, s->reason);
    return NULL;
}

static void *ctrl_main(void *arg)
{
    rp_stream *s = arg;
    uint8_t p[8192];
    while (atomic_load(&s->running)) {
        uint16_t type;
        size_t n;
        int rc = rp_ctrl_read(&s->ctrl, &type, p, sizeof(p), &n, 500);
        if (rc == RP_E_TIMEOUT)
            continue;
        if (rc != RP_OK)
            break;
        if (type == RP_CTRL_HEARTBEAT_REQ)
            rp_ctrl_send(&s->ctrl, RP_CTRL_HEARTBEAT_REP, NULL, 0);
    }
    return NULL;
}

static void fail(rp_stream *s, char reason[32], const char *why)
{
    if (reason && !reason[0])
        snprintf(reason, 32, "%s", why);
    (void)s;
}

rp_stream *rp_stream_open(const char *host, const uint8_t regist_key[16], const uint8_t rp_key[16], const rp_stream_cfg *cfg,
                          const rp_stream_cb *cb, char reason[32])
{
    reason[0] = 0;
    rp_stream *s = calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    s->cb = *cb;
    s->cfg = *cfg;
    if (!s->cfg.mtu)
        s->cfg.mtu = RP_TK_MTU_LAN;
    s->last_index = -1;
    s->ctrl.fd = -1;
    s->tk.fd = -1;
    pthread_mutex_init(&s->pad_lock, NULL);
    notify(s, RP_STREAM_STARTING, "init");
    uint8_t nonce[16];
    char why[16] = "";
    if (rp_session_init(host, regist_key, nonce, why, 5000) != RP_OK) {
        fail(s, reason, why[0] ? why : "init");
        goto bad;
    }
    int rc = RP_E_NET;
    for (int attempt = 0; attempt < 8 && !cancelled(s); attempt++) {
        rc = rp_ctrl_open(&s->ctrl, host, regist_key, rp_key, nonce, cfg->codec, why, 8000);
        if (rc == RP_OK || (strcmp(why, "80108bff") != 0 && strcmp(why, "net") != 0))
            break;
        rp_ctrl_close(&s->ctrl);
        rp_sleep_ms(1000);
    }
    if (rc != RP_OK) {
        fail(s, reason, why[0] ? why : "ctrl");
        goto bad;
    }
    notify(s, RP_STREAM_STARTING, "ctrl");
    rc = RP_E_TIMEOUT;
    for (int i = 0; i < 15 && rc == RP_E_TIMEOUT && !cancelled(s); i++)
        rc = rp_ctrl_wait_session(&s->ctrl, 1000);
    if (rc != RP_OK) {
        fail(s, reason, s->ctrl.login_pin_wanted ? "login_pin" : "session");
        goto bad;
    }
    rp_ctrl_send(&s->ctrl, RP_CTRL_DUALSENSE_ENABLE, rp_dualsense_enable, sizeof(rp_dualsense_enable));
    rp_ctrl_send(&s->ctrl, RP_CTRL_DUALSENSE_CONNECT, rp_dualsense_connect, sizeof(rp_dualsense_connect));
    atomic_store(&s->running, 1);
    if (pthread_create(&s->ctrl_thread, NULL, ctrl_main, s) != 0) {
        fail(s, reason, "thread");
        goto bad;
    }
    s->threads = 1;
    if (rp_takion_connect(&s->tk, host, RP_STREAM_PORT, 5000) != RP_OK) {
        fail(s, reason, "takion");
        goto bad;
    }
    s->tk.mtu = s->cfg.mtu;
    notify(s, RP_STREAM_STARTING, "takion");
    rp_ecdh ecdh;
    uint8_t hk[16], sig[32];
    if (rp_ecdh_generate(&ecdh) != 0 || rp_random(hk, sizeof(hk)) != 0) {
        fail(s, reason, "crypto");
        goto bad;
    }
    rp_ecdh_sign(hk, ecdh.pub, sig);
    char json[2048];
    build_launch(s, hk, json, sizeof(json));
    size_t jn = strlen(json) + 1;
    uint8_t ks[2048], enc[2048];
    rp_ctrl_launch_keystream(&s->ctrl, ks, jn);
    for (size_t i = 0; i < jn; i++)
        enc[i] = (uint8_t)((uint8_t)json[i] ^ ks[i]);
    char spec[2900];
    rp_b64_encode(enc, jn, spec);
    uint8_t big[4096];
    size_t bn = rp_msg_big(big, sizeof(big), s->ctrl.session_id, spec, ecdh.pub, sig);
    if (!bn || rp_takion_send_data(&s->tk, 1, big, bn) != RP_OK) {
        fail(s, reason, "big");
        goto bad;
    }
    if (pump_until(s, &s->have_bang, HANDSHAKE_MS) != RP_OK) {
        fail(s, reason, s->reason[0] ? "refused" : "bang");
        goto bad;
    }
    if (!s->bang.key_accepted || !s->bang.version_accepted || s->bang.pub_len != 65 || s->bang.sig_len != 32) {
        fail(s, reason, "bang_rejected");
        goto bad;
    }
    uint8_t secret[32];
    if (rp_ecdh_derive(&ecdh, s->bang.pub, s->bang.sig, hk, secret) != 0) {
        fail(s, reason, "ecdh");
        goto bad;
    }
    rp_takion_crypt(&s->tk, hk, secret);
    memset(secret, 0, sizeof(secret));
    notify(s, RP_STREAM_STARTING, "crypt");
    if (pump_until(s, &s->have_info, HANDSHAKE_MS) != RP_OK) {
        fail(s, reason, "streaminfo");
        goto bad;
    }
    rp_av_cb avcb = {s, on_video, on_audio, on_lost};
    s->av = rp_av_new(&avcb, cfg->codec != RP_CODEC_H264);
    if (!s->av) {
        fail(s, reason, "memory");
        goto bad;
    }
    uint8_t m[64];
    size_t mn = rp_msg_simple(m, sizeof(m), RP_MSG_STREAMINFOACK);
    rp_takion_send_data(&s->tk, 9, m, mn);
    mn = rp_msg_controller(m, sizeof(m), RP_CONTROLLER_DUALSENSE);
    rp_takion_send_data(&s->tk, 1, m, mn);
    for (int i = 0; i < s->nearly; i++) {
        handle_av(s, s->early[i], s->early_len[i]);
        free(s->early[i]);
        s->early[i] = NULL;
    }
    s->nearly = 0;
    if (pthread_create(&s->net_thread, NULL, net_main, s) != 0) {
        fail(s, reason, "thread");
        goto bad;
    }
    s->threads = 2;
    notify(s, RP_STREAM_RUNNING, "");
    return s;
bad:
    rp_stream_close(s);
    return NULL;
}

void rp_stream_pad(rp_stream *s, const rp_pad *pad)
{
    pthread_mutex_lock(&s->pad_lock);
    size_t len = 0;
    uint8_t count = 0, packet[sizeof(s->queue[0])];
    while (rp_history_next(&s->history, &s->pad_prev, pad, packet, sizeof(packet), &len, &count)) {
        if (s->queue_n == HIST_QUEUE) {
            s->queue_head = (s->queue_head + 1) % HIST_QUEUE;
            s->queue_n--;
        }
        int slot = (s->queue_head + s->queue_n++) % HIST_QUEUE;
        memcpy(s->queue[slot], packet, len);
        s->queue_len[slot] = len;
        s->queue_count[slot] = count;
    }
    s->pad = *pad;
    pthread_mutex_unlock(&s->pad_lock);
}

size_t rp_stream_audio_header(rp_stream *s, uint8_t *out, size_t cap)
{
    size_t n = s->info.audio_header_len < cap ? s->info.audio_header_len : cap;
    memcpy(out, s->info.audio_header, n);
    return n;
}

void rp_stream_stats(rp_stream *s, unsigned *frames, unsigned *lost, unsigned *bad_mac)
{
    *frames = atomic_load(&s->frames);
    *lost = atomic_load(&s->lost);
    *bad_mac = (unsigned)s->tk.bad_mac;
}

void rp_stream_close(rp_stream *s)
{
    if (!s)
        return;
    int was = atomic_exchange(&s->running, 0);
    if (s->threads >= 2)
        pthread_join(s->net_thread, NULL);
    if (s->tk.fd >= 0 && s->tk.crypt_on) {
        uint8_t m[128];
        size_t n = rp_msg_disconnect(m, sizeof(m), "Client Disconnecting");
        if (n)
            rp_takion_send_data(&s->tk, 1, m, n);
        rp_sleep_ms(200);
    }
    rp_ctrl_shutdown(&s->ctrl);
    if (s->threads >= 1)
        pthread_join(s->ctrl_thread, NULL);
    if (s->ctrl.fd >= 0)
        rp_ctrl_close(&s->ctrl);
    if (s->tk.fd >= 0)
        rp_takion_close(&s->tk);
    if (s->av)
        rp_av_free(s->av);
    for (int i = 0; i < s->nearly; i++)
        free(s->early[i]);
    pthread_mutex_destroy(&s->pad_lock);
    (void)was;
    free(s);
}
