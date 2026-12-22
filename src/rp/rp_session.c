#include "rp_session.h"
#include "rp.h"
#include "rp_crypt.h"
#include "rp_net.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <mbedtls/sha256.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define CTRL_MAX 8192
#define REOPEN_MS 3000
#define REOPEN_NAP_US 50000
#define REST_INIT_MS 5000
#define REST_CTRL_MS 8000
#define REST_SETTLE_MS 1500

static const char b64t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

void rp_b64_encode(const uint8_t *in, size_t n, char *out)
{
    size_t j = 0;
    for (size_t i = 0; i < n; i += 3) {
        size_t rem = n - i;
        uint32_t v = (uint32_t)in[i] << 16 | (rem > 1 ? (uint32_t)in[i + 1] << 8 : 0) | (rem > 2 ? in[i + 2] : 0);
        out[j++] = b64t[v >> 18 & 63];
        out[j++] = b64t[v >> 12 & 63];
        out[j++] = rem > 1 ? b64t[v >> 6 & 63] : '=';
        out[j++] = rem > 2 ? b64t[v & 63] : '=';
    }
    out[j] = 0;
}

int rp_b64_decode(const char *in, uint8_t *out, size_t cap)
{
    uint32_t acc = 0;
    int bits = 0;
    size_t n = 0;
    for (; *in && *in != '='; in++) {
        const char *p = strchr(b64t, *in);
        if (!p || !*in)
            return -1;
        acc = acc << 6 | (uint32_t)(p - b64t);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (n >= cap)
                return -1;
            out[n++] = (uint8_t)(acc >> bits);
        }
    }
    return (int)n;
}

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int header_value(const char *head, const char *name, char *out, size_t cap)
{
    size_t k = strlen(name);
    for (const char *p = head; p && *p;) {
        if (strncasecmp(p, name, k) == 0 && p[k] == ':') {
            const char *v = p + k + 1;
            while (*v == ' ')
                v++;
            size_t len = strcspn(v, "\r\n");
            if (len >= cap)
                len = cap - 1;
            memcpy(out, v, len);
            out[len] = 0;
            return 0;
        }
        p = strstr(p, "\r\n");
        if (p)
            p += 2;
    }
    return -1;
}

static void key_hex(const uint8_t regist_key[16], char out[33])
{
    size_t n = 0;
    while (n < 16 && regist_key[n])
        n++;
    for (size_t i = 0; i < n; i++)
        snprintf(out + i * 2, 3, "%02x", regist_key[i]);
    out[n * 2] = 0;
}

static int status_reason(const char *head, char reason[16])
{
    int status = strncmp(head, "HTTP/1.", 7) == 0 ? atoi(head + 9) : 0;
    if (status != 200 && header_value(head, "RP-Application-Reason", reason, 16) != 0)
        snprintf(reason, 16, "http%d", status);
    return status;
}

int rp_session_init(const char *host, const uint8_t regist_key[16], uint8_t nonce[16], char reason[16], int timeout_ms)
{
    reason[0] = 0;
    char hex[33], req[512];
    key_hex(regist_key, hex);
    int n = snprintf(req, sizeof(req),
                     "GET /sie/ps5/rp/sess/init HTTP/1.1\r\nHost: %s:%d\r\nUser-Agent: remoteplay Windows\r\nConnection: close\r\n"
                     "Content-Length: 0\r\nRP-Registkey: %s\r\nRp-Version: 1.0\r\n\r\n",
                     host, RP_PORT, hex);
    char resp[4096];
    int got = rp_tcp_exchange(host, RP_PORT, req, (size_t)n, resp, sizeof(resp) - 1, timeout_ms);
    if (got <= 0) {
        snprintf(reason, 16, "%s", got == 0 ? "empty" : "net");
        return got == 0 ? RP_E_REFUSED : got;
    }
    resp[got] = 0;
    if (status_reason(resp, reason) != 200)
        return RP_E_REFUSED;
    char b64[64];
    if (header_value(resp, "RP-Nonce", b64, sizeof(b64)) != 0 || rp_b64_decode(b64, nonce, 16) != 16)
        return RP_E_BAD;
    return RP_OK;
}

static int send_all(int fd, const void *buf, size_t n)
{
    size_t sent = 0;
    while (sent < n) {
        ssize_t s = send(fd, (const char *)buf + sent, n - sent, MSG_NOSIGNAL);
        if (s < 0 && errno == EINTR)
            continue;
        if (s <= 0)
            return -1;
        sent += (size_t)s;
    }
    return 0;
}

static int recv_full(int fd, uint8_t *buf, size_t n, long long deadline)
{
    size_t got = 0;
    while (got < n) {
        long long left = deadline - now_ms();
        if (left <= 0)
            return RP_E_TIMEOUT;
        struct pollfd p = {fd, POLLIN, 0};
        int r = poll(&p, 1, (int)left);
        if (r == 0)
            return RP_E_TIMEOUT;
        if (r < 0) {
            if (errno == EINTR)
                continue;
            return RP_E_NET;
        }
        ssize_t k = recv(fd, buf + got, n - got, 0);
        if (k == 0)
            return RP_E_NET;
        if (k < 0) {
            if (errno == EINTR || errno == EAGAIN)
                continue;
            return RP_E_NET;
        }
        got += (size_t)k;
    }
    return RP_OK;
}

static void enc_b64(const rp_ctrl *c, uint64_t counter, const uint8_t *plain, size_t n, char *out)
{
    uint8_t enc[64];
    rp_ctrl_crypt(c->bright, c->ambassador, counter, 1, plain, enc, n);
    rp_b64_encode(enc, n, out);
}

static int connect_patient(const struct sockaddr_in *sa, int timeout_ms)
{
    long long until = now_ms() + (timeout_ms < REOPEN_MS ? timeout_ms : REOPEN_MS);
    struct timeval tv = {timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    int one = 1;
    for (;;) {
        int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0)
            return -1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (connect(fd, (const struct sockaddr *)sa, sizeof(*sa)) == 0)
            return fd;
        int e = errno;
        close(fd);
        if (e != ECONNREFUSED || now_ms() >= until)
            return -1;
        usleep(REOPEN_NAP_US);
    }
}

int rp_ctrl_open(rp_ctrl *c, const char *host, const uint8_t regist_key[16], const uint8_t rp_key[16], const uint8_t nonce[16], int codec,
                 char reason[16], int timeout_ms)
{
    memset(c, 0, sizeof(*c));
    c->fd = -1;
    reason[0] = 0;
    pthread_mutex_init(&c->send_lock, NULL);
    memcpy(c->nonce, nonce, 16);
    rp_ctrl_ambassador(nonce, c->ambassador);
    rp_ctrl_bright(rp_key, nonce, c->bright);
    uint8_t did[32] = {0x00, 0x18, 0x00, 0x00, 0x00, 0x07, 0x00, 0x40, 0x00, 0x80};
    uint8_t md[32];
    mbedtls_sha256(regist_key, 16, md, 0);
    memcpy(did + 10, md, 16);
    static const uint8_t os[10] = "Win10.0.0";
    uint8_t zero4[4] = {0}, stype[4] = {(uint8_t)codec, 0, 0, 0};
    char auth[48], d[64], ost[24], br[16], st[16];
    enc_b64(c, 0, regist_key, 16, auth);
    enc_b64(c, 1, did, sizeof(did), d);
    enc_b64(c, 2, os, sizeof(os), ost);
    enc_b64(c, 3, zero4, 4, br);
    enc_b64(c, 4, stype, 4, st);
    char req[1024];
    int n = snprintf(req, sizeof(req),
                     "GET /sie/ps5/rp/sess/ctrl HTTP/1.1\r\nHost: %s:%d\r\nUser-Agent: remoteplay Windows\r\nConnection: keep-alive\r\n"
                     "Content-Length: 0\r\nRP-Auth: %s\r\nRP-Version: 1.0\r\nRP-Did: %s\r\nRP-ControllerType: 3\r\nRP-ClientType: 11\r\n"
                     "RP-OSType: %s\r\nRP-ConPath: 1\r\nRP-StartBitrate: %s\r\nRP-StreamingType: %s\r\n\r\n",
                     host, RP_PORT, auth, d, ost, br, st);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(RP_PORT);
    if (inet_pton(AF_INET, host, &sa.sin_addr) != 1)
        return RP_E_BAD;
    c->fd = connect_patient(&sa, timeout_ms);
    if (c->fd < 0 || send_all(c->fd, req, (size_t)n) != 0) {
        snprintf(reason, 16, "net");
        return RP_E_NET;
    }
    long long deadline = now_ms() + timeout_ms;
    char head[4096];
    size_t hn = 0;
    while (hn + 1 < sizeof(head)) {
        if (recv_full(c->fd, (uint8_t *)head + hn, 1, deadline) != RP_OK) {
            snprintf(reason, 16, "net");
            return RP_E_NET;
        }
        hn++;
        if (hn >= 4 && memcmp(head + hn - 4, "\r\n\r\n", 4) == 0)
            break;
    }
    head[hn] = 0;
    if (status_reason(head, reason) != 200)
        return RP_E_REFUSED;
    c->send_counter = 5;
    c->recv_counter = 1;
    return RP_OK;
}

int rp_ctrl_send(rp_ctrl *c, uint16_t type, const uint8_t *payload, size_t n)
{
    if (n > CTRL_MAX - 8)
        return RP_E_BAD;
    uint8_t buf[CTRL_MAX];
    buf[0] = (uint8_t)(n >> 24);
    buf[1] = (uint8_t)(n >> 16);
    buf[2] = (uint8_t)(n >> 8);
    buf[3] = (uint8_t)n;
    buf[4] = (uint8_t)(type >> 8);
    buf[5] = (uint8_t)type;
    buf[6] = 0;
    buf[7] = 0;
    pthread_mutex_lock(&c->send_lock);
    if (n)
        rp_ctrl_crypt(c->bright, c->ambassador, c->send_counter++, 1, payload, buf + 8, n);
    int rc = c->fd >= 0 && send_all(c->fd, buf, n + 8) == 0 ? RP_OK : RP_E_NET;
    pthread_mutex_unlock(&c->send_lock);
    return rc;
}

int rp_ctrl_read(rp_ctrl *c, uint16_t *type, uint8_t *payload, size_t cap, size_t *len, int timeout_ms)
{
    uint8_t h[8];
    long long deadline = now_ms() + timeout_ms;
    int rc = recv_full(c->fd, h, 8, deadline);
    if (rc != RP_OK)
        return rc;
    uint32_t n = (uint32_t)h[0] << 24 | (uint32_t)h[1] << 16 | (uint32_t)h[2] << 8 | h[3];
    *type = (uint16_t)(h[4] << 8 | h[5]);
    if (n > CTRL_MAX || n > cap)
        return RP_E_BAD;
    if (n) {
        uint8_t enc[CTRL_MAX];
        rc = recv_full(c->fd, enc, n, now_ms() + 5000);
        if (rc != RP_OK)
            return rc;
        rp_ctrl_crypt(c->bright, c->ambassador, c->recv_counter++, 0, enc, payload, n);
    }
    *len = n;
    return RP_OK;
}

static int session_id_ok(const uint8_t *p, size_t n, char *out, size_t cap)
{
    if (n < 1 || p[0] + 1u != n || p[0] < 24 || p[0] >= cap)
        return 0;
    for (size_t i = 1; i < n; i++)
        if (!isalnum(p[i]))
            return 0;
    memcpy(out, p + 1, p[0]);
    out[p[0]] = 0;
    return 1;
}

int rp_ctrl_wait_session(rp_ctrl *c, int timeout_ms)
{
    long long deadline = now_ms() + timeout_ms;
    for (;;) {
        long long left = deadline - now_ms();
        if (left <= 0)
            return RP_E_TIMEOUT;
        uint16_t type;
        uint8_t p[CTRL_MAX];
        size_t n = 0;
        int rc = rp_ctrl_read(c, &type, p, sizeof(p), &n, (int)left);
        if (rc != RP_OK)
            return rc;
        if (type == RP_CTRL_HEARTBEAT_REQ) {
            rp_ctrl_send(c, RP_CTRL_HEARTBEAT_REP, NULL, 0);
        } else if (type == RP_CTRL_LOGIN_PIN_REQ) {
            c->login_pin_wanted = 1;
            return RP_E_REFUSED;
        } else if (type == RP_CTRL_SESSION_ID) {
            if (!session_id_ok(p, n, c->session_id, sizeof(c->session_id))) {
                uint8_t rnd[48];
                char b[72];
                rp_random(rnd, sizeof(rnd));
                rp_b64_encode(rnd, sizeof(rnd), b);
                snprintf(c->session_id, sizeof(c->session_id), "%ld%s", (long)(time(NULL) % 1000000), b);
            }
            return RP_OK;
        }
    }
}

void rp_ctrl_launch_keystream(const rp_ctrl *c, uint8_t *out, size_t n)
{
    uint8_t *zero = calloc(1, n);
    if (!zero) {
        memset(out, 0, n);
        return;
    }
    rp_ctrl_crypt(c->bright, c->ambassador, 0, 1, zero, out, n);
    free(zero);
}

void rp_ctrl_shutdown(rp_ctrl *c)
{
    if (c->fd >= 0)
        shutdown(c->fd, SHUT_RDWR);
}

void rp_ctrl_close(rp_ctrl *c)
{
    if (c->fd >= 0) {
        shutdown(c->fd, SHUT_RDWR);
        close(c->fd);
    }
    c->fd = -1;
    pthread_mutex_destroy(&c->send_lock);
}

int rp_rest(const char *host, const uint8_t regist_key[16], const uint8_t rp_key[16], char reason[16])
{
    uint8_t nonce[16];
    int rc = rp_session_init(host, regist_key, nonce, reason, REST_INIT_MS);
    if (rc != RP_OK)
        return rc;
    rp_ctrl c;
    rc = rp_ctrl_open(&c, host, regist_key, rp_key, nonce, RP_CODEC_H264, reason, REST_CTRL_MS);
    if (rc == RP_OK) {
        rc = rp_ctrl_send(&c, RP_CTRL_REST_MODE, NULL, 0);
        rp_sleep_ms(REST_SETTLE_MS);
    }
    rp_ctrl_close(&c);
    return rc;
}
