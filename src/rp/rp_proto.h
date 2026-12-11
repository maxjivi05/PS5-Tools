#ifndef PS5T_RP_PROTO_H
#define PS5T_RP_PROTO_H

#include <stddef.h>
#include <stdint.h>

#define RP_MSG_BIG 0x00
#define RP_MSG_BANG 0x01
#define RP_MSG_HEARTBEAT 0x03
#define RP_MSG_CORRUPTFRAME 0x05
#define RP_MSG_DISCONNECT 0x08
#define RP_MSG_STREAMINFO 0x0d
#define RP_MSG_STREAMINFOACK 0x0e
#define RP_MSG_CONTROLLER 0x15
#define RP_MSG_IDRREQUEST 0x19

#define RP_DATA_PROTOBUF 0
#define RP_DATA_RUMBLE 7
#define RP_DATA_PAD_INFO 9
#define RP_DATA_TRIGGERS 11

#define RP_CONTROLLER_DUALSHOCK4 2
#define RP_CONTROLLER_DUALSENSE 6

#define RP_CTRL_DUALSENSE_CONNECT 0x0011
#define RP_CTRL_DUALSENSE_ENABLE 0x0013

#define RP_TRIGGER_EFFECT 10

#define RP_MAX_RES 4
#define RP_HEADER_MAX 512

typedef struct {
    uint8_t *buf;
    size_t cap;
    size_t len;
    int overflow;
} rp_pb;

typedef struct {
    int width;
    int height;
    uint8_t header[RP_HEADER_MAX];
    size_t header_len;
} rp_resolution;

typedef struct {
    int type;
    int key_accepted;
    int version_accepted;
    uint8_t pub[65];
    size_t pub_len;
    uint8_t sig[32];
    size_t sig_len;
    rp_resolution res[RP_MAX_RES];
    int nres;
    uint8_t audio_header[32];
    size_t audio_header_len;
    char reason[96];
} rp_msg;

typedef struct {
    uint8_t type_left;
    uint8_t type_right;
    uint8_t left[RP_TRIGGER_EFFECT];
    uint8_t right[RP_TRIGGER_EFFECT];
} rp_triggers;

extern const uint8_t rp_dualsense_enable[3];
extern const uint8_t rp_dualsense_connect[16];

void rp_pb_init(rp_pb *p, uint8_t *buf, size_t cap);
void rp_pb_varint(rp_pb *p, int field, uint64_t v);
void rp_pb_bytes(rp_pb *p, int field, const void *data, size_t n);
size_t rp_msg_simple(uint8_t *out, size_t cap, int type);
size_t rp_msg_big(uint8_t *out, size_t cap, const char *session_id, const char *launch_spec, const uint8_t pub[65], const uint8_t sig[32]);
size_t rp_msg_controller(uint8_t *out, size_t cap, int controller_type);
size_t rp_msg_corrupt(uint8_t *out, size_t cap, uint32_t from, uint32_t to);
size_t rp_msg_disconnect(uint8_t *out, size_t cap, const char *reason);
int rp_msg_parse(const uint8_t *in, size_t n, rp_msg *out);
int rp_data_rumble(const uint8_t *in, size_t n, uint8_t *left, uint8_t *right);
int rp_data_triggers(const uint8_t *in, size_t n, rp_triggers *out);
int rp_haptics_level(const uint8_t *pcm, size_t n, uint8_t *left, uint8_t *right);

#endif
