#include "rp_takion.h"
#include "rp.h"
#include "rp_net.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define CH_DATA 0x00
#define CH_INIT 0x01
#define CH_INIT_ACK 0x02
#define CH_DATA_ACK 0x03
#define CH_COOKIE 0x0a
#define CH_COOKIE_ACK 0x0b
#define A_RWND 0x00019000u
#define RESEND_MS 200
#define MAX_TRIES 10

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void be16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] << 8 | p[1]);
}

static int seq_lt(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b) < 0;
}

uint64_t rp_tk_extend(uint64_t last, uint32_t low)
{
    uint64_t base = last & ~0xffffffffULL;
    uint64_t c = base | low;
    if (c + 0x80000000ULL < last)
        c += 0x100000000ULL;
    else if (c > last + 0x80000000ULL && c >= 0x100000000ULL)
        c -= 0x100000000ULL;
    return c;
}

static size_t control_head(uint8_t *pkt, uint32_t tag, uint8_t chunk, uint8_t flags, size_t payload)
{
    pkt[0] = RP_TK_CONTROL;
    be32(pkt + 1, tag);
    memset(pkt + 5, 0, 8);
    pkt[13] = chunk;
    pkt[14] = flags;
    be16(pkt + 15, (uint16_t)(payload + 4));
    return 17;
}

static uint64_t advance(rp_takion *t, size_t len)
{
    if (!t->crypt_on)
        return 0;
    uint64_t at = t->key_pos;
    t->key_pos += len + (len % 16);
    return at;
}

static void seal_control(rp_takion *t, uint8_t *pkt, size_t n, uint64_t key_pos)
{
    if (!t->crypt_on)
        return;
    memset(pkt + 5, 0, 8);
    uint8_t tag[4];
    rp_gk_gmac(&t->gk_local, key_pos, pkt, n, tag);
    memcpy(pkt + 5, tag, 4);
    be32(pkt + 9, (uint32_t)key_pos);
}

static int raw_send(rp_takion *t, const uint8_t *pkt, size_t n)
{
    return send(t->fd, pkt, n, 0) == (ssize_t)n ? RP_OK : RP_E_NET;
}

int rp_takion_recv(rp_takion *t, uint8_t *buf, size_t cap, int timeout_ms)
{
    struct pollfd p = {t->fd, POLLIN, 0};
    int r = poll(&p, 1, timeout_ms);
    if (r == 0)
        return RP_E_TIMEOUT;
    if (r < 0)
        return errno == EINTR ? RP_E_TIMEOUT : RP_E_NET;
    ssize_t k = recv(t->fd, buf, cap, 0);
    if (k < 0)
        return errno == EAGAIN || errno == EINTR ? RP_E_TIMEOUT : RP_E_NET;
    t->last_rx = now_ms();
    return (int)k;
}

static int await_chunk(rp_takion *t, uint8_t chunk, uint8_t *pkt, size_t cap, long long deadline)
{
    while (now_ms() < deadline) {
        int n = rp_takion_recv(t, pkt, cap, (int)(deadline - now_ms()));
        if (n == RP_E_TIMEOUT)
            break;
        if (n < 0)
            return n;
        if (n >= 17 && (pkt[0] & 0xf) == RP_TK_CONTROL && pkt[13] == chunk && rd32(pkt + 1) == t->tag_local)
            return n;
    }
    return RP_E_TIMEOUT;
}

int rp_takion_connect(rp_takion *t, const char *host, int port, int timeout_ms)
{
    memset(t, 0, sizeof(*t));
    t->fd = -1;
    pthread_mutex_init(&t->lock, NULL);
    t->mtu = RP_TK_MTU_LAN;
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &sa.sin_addr) != 1)
        return RP_E_BAD;
    t->fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (t->fd < 0)
        return RP_E_NET;
    int rcv = 4 << 20;
    setsockopt(t->fd, SOL_SOCKET, SO_RCVBUF, &rcv, sizeof(rcv));
    if (connect(t->fd, (struct sockaddr *)&sa, sizeof(sa)) != 0)
        return RP_E_NET;
    uint32_t tag;
    if (rp_random(&tag, sizeof(tag)) != 0)
        return RP_E_NET;
    t->tag_local = tag | 1;
    t->tsn_next = t->tag_local;
    uint8_t pkt[RP_TK_PKT];
    int got = RP_E_TIMEOUT;
    for (int i = 0; i < 3 && got == RP_E_TIMEOUT; i++) {
        size_t h = control_head(pkt, 0, CH_INIT, 0, 16);
        be32(pkt + h, t->tag_local);
        be32(pkt + h + 4, A_RWND);
        be16(pkt + h + 8, 0x64);
        be16(pkt + h + 10, 0x64);
        be32(pkt + h + 12, t->tag_local);
        if (raw_send(t, pkt, h + 16) != RP_OK)
            return RP_E_NET;
        got = await_chunk(t, CH_INIT_ACK, pkt, sizeof(pkt), now_ms() + timeout_ms);
    }
    if (got < 17 + 0x30)
        return got < 0 ? got : RP_E_BAD;
    t->tag_remote = rd32(pkt + 17);
    if (!t->tag_remote)
        return RP_E_BAD;
    t->remote_next = t->tag_remote;
    uint8_t cookie[32];
    memcpy(cookie, pkt + 17 + 0x10, 32);
    got = RP_E_TIMEOUT;
    for (int i = 0; i < 3 && got == RP_E_TIMEOUT; i++) {
        size_t h = control_head(pkt, t->tag_remote, CH_COOKIE, 0, 32);
        memcpy(pkt + h, cookie, 32);
        if (raw_send(t, pkt, h + 32) != RP_OK)
            return RP_E_NET;
        got = await_chunk(t, CH_COOKIE_ACK, pkt, sizeof(pkt), now_ms() + timeout_ms);
    }
    return got > 0 ? RP_OK : got;
}

void rp_takion_crypt(rp_takion *t, const uint8_t handshake_key[16], const uint8_t secret[32])
{
    pthread_mutex_lock(&t->lock);
    rp_gk_init(&t->gk_local, RP_GK_LOCAL, handshake_key, secret);
    rp_gk_init(&t->gk_remote, RP_GK_REMOTE, handshake_key, secret);
    t->crypt_on = 1;
    pthread_mutex_unlock(&t->lock);
}

static int send_chunk(rp_takion *t, uint16_t channel, const uint8_t *data, size_t n, int first, int last, size_t key_len)
{
    uint8_t pkt[RP_TK_PKT];
    size_t payload = 8 + (first ? 1 : 0) + n;
    if (17 + payload > sizeof(pkt))
        return RP_E_BAD;
    size_t h = control_head(pkt, t->tag_remote, CH_DATA, last ? 1 : 0, payload);
    uint32_t tsn = t->tsn_next++;
    be32(pkt + h, tsn);
    be16(pkt + h + 4, channel);
    pkt[h + 6] = 0;
    pkt[h + 7] = 0;
    size_t o = h + 8;
    if (first)
        pkt[o++] = 0;
    memcpy(pkt + o, data, n);
    size_t total = o + n;
    uint64_t kp = advance(t, key_len);
    seal_control(t, pkt, total, kp);
    int slot = -1;
    for (int i = 0; i < RP_TK_PENDING; i++)
        if (!t->pending[i].n) {
            slot = i;
            break;
        }
    if (slot >= 0) {
        memcpy(t->pending[slot].pkt, pkt, total);
        t->pending[slot].n = total;
        t->pending[slot].tsn = tsn;
        t->pending[slot].sent_at = now_ms();
        t->pending[slot].tries = 1;
    }
    return raw_send(t, pkt, total);
}

int rp_takion_send_data(rp_takion *t, uint16_t channel, const uint8_t *msg, size_t n)
{
    size_t room = (size_t)t->mtu - 50;
    pthread_mutex_lock(&t->lock);
    int rc;
    if (n + 26 <= room) {
        rc = send_chunk(t, channel, msg, n, 1, 1, n);
    } else {
        size_t off = 0;
        rc = RP_OK;
        int first = 1;
        while (off < n && rc == RP_OK) {
            size_t take = first ? room - 26 : room - 25;
            if (take > n - off)
                take = n - off;
            rc = send_chunk(t, channel, msg + off, take, first, off + take == n, take);
            off += take;
            first = 0;
        }
    }
    pthread_mutex_unlock(&t->lock);
    return rc;
}

static void send_ack(rp_takion *t, uint32_t tsn)
{
    uint8_t pkt[32];
    size_t h = control_head(pkt, t->tag_remote, CH_DATA_ACK, 0, 12);
    be32(pkt + h, tsn);
    be32(pkt + h + 4, A_RWND);
    memset(pkt + h + 8, 0, 4);
    uint64_t kp = advance(t, 29);
    seal_control(t, pkt, h + 12, kp);
    raw_send(t, pkt, h + 12);
}

static int mac_offset(int kind)
{
    switch (kind) {
    case RP_TK_CONTROL:
        return 5;
    case RP_TK_VIDEO:
    case RP_TK_AUDIO:
        return 0x0a;
    case RP_TK_CONGESTION:
        return 7;
    default:
        return -1;
    }
}

int rp_takion_verify(rp_takion *t, uint8_t *pkt, size_t n, uint64_t *key_pos)
{
    int kind = pkt[0] & 0xf;
    int mo = mac_offset(kind);
    *key_pos = 0;
    if (mo < 0)
        return RP_E_BAD;
    if (!t->crypt_on)
        return RP_OK;
    size_t ko = (size_t)mo + 4;
    if (n < ko + 4)
        return RP_E_BAD;
    uint64_t kp = rp_tk_extend(t->remote_key_pos, rd32(pkt + ko));
    uint8_t got[4], saved[4], want[4];
    memcpy(got, pkt + mo, 4);
    memcpy(saved, pkt + ko, 4);
    memset(pkt + mo, 0, 4);
    if (kind == RP_TK_CONTROL || kind == RP_TK_CONGESTION)
        memset(pkt + ko, 0, 4);
    rp_gk_gmac(&t->gk_remote, kp, pkt, n, want);
    memcpy(pkt + ko, saved, 4);
    memcpy(pkt + mo, got, 4);
    if (memcmp(want, got, 4) != 0) {
        t->bad_mac++;
        return RP_E_BAD;
    }
    if (kp > t->remote_key_pos)
        t->remote_key_pos = kp;
    *key_pos = kp;
    return RP_OK;
}

static void deliver_held(rp_takion *t, rp_tk_data_fn fn, void *user)
{
    int progress = 1;
    while (progress) {
        progress = 0;
        for (int i = 0; i < RP_TK_HOLD; i++) {
            rp_tk_held *h = &t->held[i];
            if (h->used && h->tsn == t->remote_next) {
                t->remote_next++;
                h->used = 0;
                fn(user, h->channel, h->type, h->data, h->n);
                progress = 1;
            } else if (h->used && seq_lt(h->tsn, t->remote_next)) {
                h->used = 0;
            }
        }
    }
}

int rp_takion_control(rp_takion *t, uint8_t *pkt, size_t n, rp_tk_data_fn fn, void *user)
{
    if (n < 17 || rd32(pkt + 1) != t->tag_local)
        return RP_E_BAD;
    uint16_t len = rd16(pkt + 15);
    if ((size_t)len + 13 != n || len < 4)
        return RP_E_BAD;
    const uint8_t *p = pkt + 17;
    size_t pn = (size_t)len - 4;
    uint8_t chunk = pkt[13];
    pthread_mutex_lock(&t->lock);
    if (chunk == CH_DATA_ACK && pn >= 4) {
        uint32_t upto = rd32(p);
        for (int i = 0; i < RP_TK_PENDING; i++)
            if (t->pending[i].n && !seq_lt(upto, t->pending[i].tsn))
                t->pending[i].n = 0;
    } else if (chunk == CH_DATA && pn >= 8) {
        uint32_t tsn = rd32(p);
        uint16_t channel = rd16(p + 4);
        uint8_t type = pn > 8 ? p[8] : 0;
        const uint8_t *data = pn > 9 ? p + 9 : p + pn;
        size_t dn = pn > 9 ? pn - 9 : 0;
        if (seq_lt(tsn, t->remote_next)) {
            send_ack(t, t->remote_next - 1);
        } else {
            int stored = 0;
            for (int i = 0; i < RP_TK_HOLD && !stored; i++)
                if (t->held[i].used && t->held[i].tsn == tsn)
                    stored = 1;
            for (int i = 0; i < RP_TK_HOLD && !stored; i++) {
                if (!t->held[i].used && dn <= sizeof(t->held[i].data)) {
                    t->held[i].used = 1;
                    t->held[i].tsn = tsn;
                    t->held[i].channel = channel;
                    t->held[i].type = type;
                    memcpy(t->held[i].data, data, dn);
                    t->held[i].n = dn;
                    stored = 1;
                }
            }
            pthread_mutex_unlock(&t->lock);
            deliver_held(t, fn, user);
            pthread_mutex_lock(&t->lock);
            send_ack(t, t->remote_next - 1);
            pthread_mutex_unlock(&t->lock);
            return RP_OK;
        }
    }
    pthread_mutex_unlock(&t->lock);
    return RP_OK;
}

void rp_takion_resend(rp_takion *t)
{
    long long now = now_ms();
    pthread_mutex_lock(&t->lock);
    for (int i = 0; i < RP_TK_PENDING; i++) {
        rp_tk_pending *p = &t->pending[i];
        if (!p->n || now - p->sent_at < RESEND_MS)
            continue;
        if (p->tries >= MAX_TRIES) {
            p->n = 0;
            continue;
        }
        raw_send(t, p->pkt, p->n);
        p->sent_at = now;
        p->tries++;
    }
    pthread_mutex_unlock(&t->lock);
}

int rp_takion_send_congestion(rp_takion *t, uint16_t received, uint16_t lost)
{
    pthread_mutex_lock(&t->lock);
    if (!t->crypt_on) {
        pthread_mutex_unlock(&t->lock);
        return RP_OK;
    }
    uint8_t pkt[15] = {RP_TK_CONGESTION};
    be16(pkt + 3, received);
    be16(pkt + 5, lost);
    uint64_t kp = advance(t, sizeof(pkt));
    uint8_t tag[4];
    rp_gk_gmac(&t->gk_local, kp, pkt, sizeof(pkt), tag);
    memcpy(pkt + 7, tag, 4);
    be32(pkt + 11, (uint32_t)kp);
    int rc = raw_send(t, pkt, sizeof(pkt));
    pthread_mutex_unlock(&t->lock);
    return rc;
}

int rp_takion_send_feedback(rp_takion *t, uint8_t kind, uint16_t seq, uint8_t count, const uint8_t *payload, size_t n)
{
    uint8_t pkt[RP_TK_PKT];
    if (n + 12 > sizeof(pkt))
        return RP_E_BAD;
    pthread_mutex_lock(&t->lock);
    if (!t->crypt_on) {
        pthread_mutex_unlock(&t->lock);
        return RP_E_BAD;
    }
    uint64_t kp = advance(t, n + 16);
    pkt[0] = kind;
    be16(pkt + 1, seq);
    pkt[3] = count;
    be32(pkt + 4, (uint32_t)kp);
    memset(pkt + 8, 0, 4);
    memcpy(pkt + 12, payload, n);
    rp_gk_apply(&t->gk_local, kp + 16, pkt + 12, n);
    uint8_t tag[4];
    rp_gk_gmac(&t->gk_local, kp, pkt, n + 12, tag);
    memcpy(pkt + 8, tag, 4);
    int rc = raw_send(t, pkt, n + 12);
    pthread_mutex_unlock(&t->lock);
    return rc;
}

void rp_takion_close(rp_takion *t)
{
    if (t->fd >= 0)
        close(t->fd);
    t->fd = -1;
    if (t->crypt_on) {
        rp_gk_free(&t->gk_local);
        rp_gk_free(&t->gk_remote);
    }
    t->crypt_on = 0;
    pthread_mutex_destroy(&t->lock);
}
