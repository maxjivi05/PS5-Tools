#include "rp.h"
#include "rp_net.h"
#include "rp_session.h"
#include "rp_stream.h"

#include <time.h>
#include <unistd.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int load_field(const char *path, const char *name, uint8_t key[16])
{
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    char buf[512] = "";
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    char pat[32];
    snprintf(pat, sizeof(pat), "\"%s\":\"", name);
    char *p = strstr(buf, pat);
    if (!p)
        return -1;
    p += strlen(pat);
    if (strlen(p) < 32)
        return -1;
    p[32] = 0;
    return rp_key_from_hex(p, key);
}

typedef struct {
    FILE *video;
    FILE *audio;
    unsigned frames;
    unsigned keyframes;
    size_t bytes;
} sink;

static int on_video(void *user, const uint8_t *d, size_t n, int key)
{
    sink *k = user;
    fwrite(d, 1, n, k->video);
    k->frames++;
    k->keyframes += key ? 1 : 0;
    k->bytes += n;
    return 0;
}

static void on_audio(void *user, const uint8_t *d, size_t n)
{
    sink *k = user;
    if (!k->audio)
        return;
    uint8_t len[2] = {(uint8_t)(n >> 8), (uint8_t)n};
    fwrite(len, 1, 2, k->audio);
    fwrite(d, 1, n, k->audio);
}

static void on_state(void *user, int state, const char *detail)
{
    (void)user;
    fprintf(stderr, "state %d %s\n", state, detail);
}

static int load_creds(const char *path, uint8_t regist[16], uint8_t rp[16])
{
    return load_field(path, "regist_key", regist) == 0 && load_field(path, "rp_key", rp) == 0 ? 0 : -1;
}

int main(int argc, char **argv)
{
    char out[512];
    if (argc >= 3 && strcmp(argv[1], "probe") == 0) {
        rp_probe_json(argv[2], 3000, out, sizeof(out));
        puts(out);
        return strstr(out, "\"ok\":true") ? 0 : 1;
    }
    if (argc >= 5 && strcmp(argv[1], "pair") == 0) {
        rp_pair_json(argv[2], argv[3], (uint32_t)strtoul(argv[4], NULL, 10), 10000, out, sizeof(out));
        puts(out);
        return strstr(out, "\"ok\":true") ? 0 : 1;
    }
    if (argc >= 4 && strcmp(argv[1], "wake") == 0) {
        uint8_t key[16], rk[16];
        if (load_creds(argv[3], key, rk) != 0) {
            fprintf(stderr, "cannot read regist_key from %s\n", argv[3]);
            return 2;
        }
        int rc = rp_wake(argv[2], key);
        printf("{\"ok\":%s,\"rc\":%d}\n", rc == RP_OK ? "true" : "false", rc);
        return rc == RP_OK ? 0 : 1;
    }
    if (argc >= 4 && strcmp(argv[1], "rest") == 0) {
        uint8_t regist[16], rk[16];
        char reason[16];
        if (load_creds(argv[3], regist, rk) != 0)
            return 2;
        int rc = rp_rest(argv[2], regist, rk, reason);
        printf("rest rc=%d reason=%s\n", rc, reason);
        return rc == RP_OK ? 0 : 1;
    }
    if (argc >= 4 && strcmp(argv[1], "session") == 0) {
        uint8_t regist[16], rk[16], nonce[16];
        char reason[16];
        if (load_creds(argv[3], regist, rk) != 0)
            return 2;
        int rc = rp_session_init(argv[2], regist, nonce, reason, 5000);
        printf("init rc=%d reason=%s\n", rc, reason);
        if (rc != RP_OK)
            return 1;
        rp_ctrl c;
        rc = rp_ctrl_open(&c, argv[2], regist, rk, nonce, RP_CODEC_H264, reason, 8000);
        printf("ctrl rc=%d reason=%s\n", rc, reason);
        if (rc == RP_OK) {
            rc = rp_ctrl_wait_session(&c, 15000);
            printf("session rc=%d id_len=%zu login_pin=%d\n", rc, strlen(c.session_id), c.login_pin_wanted);
        }
        rp_ctrl_close(&c);
        return rc == RP_OK ? 0 : 1;
    }
    if (argc >= 6 && strcmp(argv[1], "stream") == 0) {
        uint8_t regist[16], rk[16];
        if (load_creds(argv[3], regist, rk) != 0)
            return 2;
        sink k = {fopen(argv[4], "wb"), argc >= 7 ? fopen(argv[6], "wb") : NULL, 0, 0, 0};
        if (!k.video)
            return 2;
        rp_stream_cfg cfg = {1280, 720, 60, 10000, RP_CODEC_H264, 0};
        rp_stream_cb cb = {&k, on_video, on_audio, on_state, NULL, NULL, NULL, NULL};
        char reason[32];
        rp_stream *s = rp_stream_open(argv[2], regist, rk, &cfg, &cb, reason);
        if (!s) {
            printf("{\"ok\":false,\"reason\":\"%s\"}\n", reason);
            return 1;
        }
        int secs = atoi(argv[5]);
        for (int i = 0; i < secs * 10; i++) {
            rp_pad pad = {0};
            if (argc >= 8 && i == 30 && strcmp(argv[7], "tap") == 0) {
                rp_pad press = {0};
                press.buttons = RP_BTN_RIGHT;
                rp_stream_pad(s, &press);
            } else if (argc >= 8 && i >= 30 && i < 33)
                pad.buttons = strcmp(argv[7], "right") == 0 ? RP_BTN_RIGHT : strcmp(argv[7], "cross") == 0 ? RP_BTN_CROSS : RP_BTN_PS;
            rp_stream_pad(s, &pad);
            struct timespec ts = {0, 100000000};
            nanosleep(&ts, NULL);
        }
        unsigned frames, lost, bad;
        rp_stream_stats(s, &frames, &lost, &bad);
        uint8_t ah[32];
        size_t an = rp_stream_audio_header(s, ah, sizeof(ah));
        rp_stream_close(s);
        fclose(k.video);
        if (k.audio)
            fclose(k.audio);
        printf("{\"ok\":true,\"frames\":%u,\"keyframes\":%u,\"bytes\":%zu,\"lost\":%u,\"bad_mac\":%u,\"audio_header\":%zu}\n", k.frames,
               k.keyframes, k.bytes, lost, bad, an);
        return 0;
    }
    fprintf(stderr, "usage: rptool probe HOST | pair HOST ACCOUNT_B64 PIN | wake HOST KEYFILE | session HOST KEYFILE | rest HOST KEYFILE | stream HOST KEYFILE OUT.h264 SECONDS [AUDIO]\n");
    return 2;
}
