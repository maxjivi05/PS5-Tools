#ifndef PS5T_RP_TAKION_H
#define PS5T_RP_TAKION_H

#include "rp_crypt.h"

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#define RP_TK_CONTROL 0x0
#define RP_TK_HISTORY 0x1
#define RP_TK_VIDEO 0x2
#define RP_TK_AUDIO 0x3
#define RP_TK_CONGESTION 0x5
#define RP_TK_STATE 0x6

#define RP_TK_MTU_LAN 1454
#define RP_TK_PENDING 16
#define RP_TK_HOLD 64
#define RP_TK_PKT 1500

typedef void (*rp_tk_data_fn)(void *user, uint16_t channel, uint8_t type, const uint8_t *data, size_t n);

typedef struct {
    uint32_t tsn;
    uint8_t pkt[RP_TK_PKT];
    size_t n;
    long long sent_at;
    int tries;
} rp_tk_pending;

typedef struct {
    uint32_t tsn;
    uint16_t channel;
    uint8_t type;
    uint8_t data[RP_TK_PKT];
    size_t n;
    int used;
} rp_tk_held;

typedef struct {
    int fd;
    int mtu;
    uint32_t tag_local;
    uint32_t tag_remote;
    uint32_t tsn_next;
    uint32_t remote_next;
    int crypt_on;
    rp_gk gk_local;
    rp_gk gk_remote;
    uint64_t key_pos;
    uint64_t remote_key_pos;
    pthread_mutex_t lock;
    rp_tk_pending pending[RP_TK_PENDING];
    rp_tk_held held[RP_TK_HOLD];
    long long last_rx;
    int bad_mac;
} rp_takion;

int rp_takion_connect(rp_takion *t, const char *host, int port, int timeout_ms);
void rp_takion_crypt(rp_takion *t, const uint8_t handshake_key[16], const uint8_t secret[32]);
int rp_takion_send_data(rp_takion *t, uint16_t channel, const uint8_t *msg, size_t n);
int rp_takion_recv(rp_takion *t, uint8_t *buf, size_t cap, int timeout_ms);
int rp_takion_verify(rp_takion *t, uint8_t *pkt, size_t n, uint64_t *key_pos);
int rp_takion_control(rp_takion *t, uint8_t *pkt, size_t n, rp_tk_data_fn fn, void *user);
void rp_takion_resend(rp_takion *t);
int rp_takion_send_congestion(rp_takion *t, uint16_t received, uint16_t lost);
int rp_takion_send_feedback(rp_takion *t, uint8_t kind, uint16_t seq, uint8_t count, const uint8_t *payload, size_t n);
void rp_takion_close(rp_takion *t);
uint64_t rp_tk_extend(uint64_t last, uint32_t low);

#endif
