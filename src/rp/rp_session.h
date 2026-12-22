#ifndef PS5T_RP_SESSION_H
#define PS5T_RP_SESSION_H

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#define RP_CODEC_H264 1
#define RP_CODEC_HEVC 2
#define RP_CODEC_HEVC_HDR 3

#define RP_CTRL_SESSION_ID 0x0033
#define RP_CTRL_HEARTBEAT_REQ 0x00fe
#define RP_CTRL_HEARTBEAT_REP 0x01fe
#define RP_CTRL_LOGIN_PIN_REQ 0x0004
#define RP_CTRL_LOGIN_PIN_REP 0x8004
#define RP_CTRL_LOGIN 0x0005
#define RP_CTRL_REST_MODE 0x0050

typedef struct {
    int fd;
    uint8_t nonce[16];
    uint8_t ambassador[16];
    uint8_t bright[16];
    uint64_t send_counter;
    uint64_t recv_counter;
    char session_id[96];
    int login_pin_wanted;
    pthread_mutex_t send_lock;
} rp_ctrl;

int rp_b64_decode(const char *in, uint8_t *out, size_t cap);
void rp_b64_encode(const uint8_t *in, size_t n, char *out);
int rp_session_init(const char *host, const uint8_t regist_key[16], uint8_t nonce[16], char reason[16], int timeout_ms);
int rp_ctrl_open(rp_ctrl *c, const char *host, const uint8_t regist_key[16], const uint8_t rp_key[16], const uint8_t nonce[16], int codec,
                 char reason[16], int timeout_ms);
int rp_ctrl_read(rp_ctrl *c, uint16_t *type, uint8_t *payload, size_t cap, size_t *len, int timeout_ms);
int rp_ctrl_send(rp_ctrl *c, uint16_t type, const uint8_t *payload, size_t n);
int rp_ctrl_wait_session(rp_ctrl *c, int timeout_ms);
void rp_ctrl_launch_keystream(const rp_ctrl *c, uint8_t *out, size_t n);
void rp_ctrl_shutdown(rp_ctrl *c);
void rp_ctrl_close(rp_ctrl *c);
int rp_rest(const char *host, const uint8_t regist_key[16], const uint8_t rp_key[16], char reason[16]);

#endif
