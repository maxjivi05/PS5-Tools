#include "rp_proto.h"

#include <string.h>

const uint8_t rp_dualsense_enable[3] = {0x00, 0x40, 0x00};
const uint8_t rp_dualsense_connect[16] = {0xa0, 0xab, 0x51, 0xbd, 0xd1, 0x7e, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00};

void rp_pb_init(rp_pb *p, uint8_t *buf, size_t cap)
{
    p->buf = buf;
    p->cap = cap;
    p->len = 0;
    p->overflow = 0;
}

static void put(rp_pb *p, uint8_t b)
{
    if (p->len < p->cap)
        p->buf[p->len++] = b;
    else
        p->overflow = 1;
}

static void raw_varint(rp_pb *p, uint64_t v)
{
    while (v >= 0x80) {
        put(p, (uint8_t)(v | 0x80));
        v >>= 7;
    }
    put(p, (uint8_t)v);
}

void rp_pb_varint(rp_pb *p, int field, uint64_t v)
{
    raw_varint(p, (uint64_t)field << 3);
    raw_varint(p, v);
}

void rp_pb_bytes(rp_pb *p, int field, const void *data, size_t n)
{
    raw_varint(p, (uint64_t)field << 3 | 2);
    raw_varint(p, n);
    for (size_t i = 0; i < n; i++)
        put(p, ((const uint8_t *)data)[i]);
}

static size_t done(const rp_pb *p)
{
    return p->overflow ? 0 : p->len;
}

size_t rp_msg_simple(uint8_t *out, size_t cap, int type)
{
    rp_pb p;
    rp_pb_init(&p, out, cap);
    rp_pb_varint(&p, 1, (uint64_t)type);
    return done(&p);
}

size_t rp_msg_big(uint8_t *out, size_t cap, const char *session_id, const char *launch_spec, const uint8_t pub[65], const uint8_t sig[32])
{
    uint8_t inner[4096];
    rp_pb b;
    rp_pb_init(&b, inner, sizeof(inner));
    static const uint8_t key[4] = {0};
    rp_pb_varint(&b, 1, 12);
    rp_pb_bytes(&b, 2, session_id, strlen(session_id));
    rp_pb_bytes(&b, 3, launch_spec, strlen(launch_spec));
    rp_pb_bytes(&b, 4, key, sizeof(key));
    rp_pb_bytes(&b, 5, pub, 65);
    rp_pb_bytes(&b, 6, sig, 32);
    if (b.overflow)
        return 0;
    rp_pb p;
    rp_pb_init(&p, out, cap);
    rp_pb_varint(&p, 1, RP_MSG_BIG);
    rp_pb_bytes(&p, 2, inner, b.len);
    return done(&p);
}

size_t rp_msg_controller(uint8_t *out, size_t cap, int controller_type)
{
    uint8_t inner[16];
    rp_pb b;
    rp_pb_init(&b, inner, sizeof(inner));
    rp_pb_varint(&b, 2, 1);
    rp_pb_varint(&b, 3, (uint64_t)controller_type);
    rp_pb p;
    rp_pb_init(&p, out, cap);
    rp_pb_varint(&p, 1, RP_MSG_CONTROLLER);
    rp_pb_bytes(&p, 22, inner, b.len);
    return done(&p);
}

size_t rp_msg_corrupt(uint8_t *out, size_t cap, uint32_t from, uint32_t to)
{
    uint8_t inner[24];
    rp_pb b;
    rp_pb_init(&b, inner, sizeof(inner));
    rp_pb_varint(&b, 1, from);
    rp_pb_varint(&b, 2, to);
    rp_pb p;
    rp_pb_init(&p, out, cap);
    rp_pb_varint(&p, 1, RP_MSG_CORRUPTFRAME);
    rp_pb_bytes(&p, 6, inner, b.len);
    return done(&p);
}

size_t rp_msg_disconnect(uint8_t *out, size_t cap, const char *reason)
{
    uint8_t inner[128];
    rp_pb b;
    rp_pb_init(&b, inner, sizeof(inner));
    rp_pb_bytes(&b, 1, reason, strlen(reason));
    if (b.overflow)
        return 0;
    rp_pb p;
    rp_pb_init(&p, out, cap);
    rp_pb_varint(&p, 1, RP_MSG_DISCONNECT);
    rp_pb_bytes(&p, 10, inner, b.len);
    return done(&p);
}

typedef struct {
    const uint8_t *p;
    const uint8_t *end;
} rd;

static int read_varint(rd *r, uint64_t *v)
{
    *v = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (r->p >= r->end)
            return -1;
        uint8_t b = *r->p++;
        *v |= (uint64_t)(b & 0x7f) << shift;
        if (!(b & 0x80))
            return 0;
    }
    return -1;
}

static int next_field(rd *r, int *field, int *wire, uint64_t *val, const uint8_t **data, size_t *len)
{
    uint64_t key;
    if (read_varint(r, &key) != 0)
        return -1;
    *field = (int)(key >> 3);
    *wire = (int)(key & 7);
    switch (*wire) {
    case 0:
        return read_varint(r, val);
    case 1:
        if (r->end - r->p < 8)
            return -1;
        r->p += 8;
        return 0;
    case 2: {
        uint64_t n;
        if (read_varint(r, &n) != 0 || n > (uint64_t)(r->end - r->p))
            return -1;
        *data = r->p;
        *len = (size_t)n;
        r->p += n;
        return 0;
    }
    case 5:
        if (r->end - r->p < 4)
            return -1;
        r->p += 4;
        return 0;
    default:
        return -1;
    }
}

static void copy_bytes(uint8_t *dst, size_t cap, size_t *dlen, const uint8_t *src, size_t n)
{
    *dlen = n < cap ? n : cap;
    memcpy(dst, src, *dlen);
}

static int parse_bang(const uint8_t *d, size_t n, rp_msg *m)
{
    rd r = {d, d + n};
    while (r.p < r.end) {
        int f, w;
        uint64_t v = 0;
        const uint8_t *b = NULL;
        size_t bl = 0;
        if (next_field(&r, &f, &w, &v, &b, &bl) != 0)
            return -1;
        if (f == 3 && w == 0)
            m->key_accepted = v != 0;
        else if (f == 4 && w == 0)
            m->version_accepted = v != 0;
        else if (f == 8 && w == 2)
            copy_bytes(m->pub, sizeof(m->pub), &m->pub_len, b, bl);
        else if (f == 9 && w == 2)
            copy_bytes(m->sig, sizeof(m->sig), &m->sig_len, b, bl);
    }
    return 0;
}

static int parse_resolution(const uint8_t *d, size_t n, rp_resolution *res)
{
    rd r = {d, d + n};
    while (r.p < r.end) {
        int f, w;
        uint64_t v = 0;
        const uint8_t *b = NULL;
        size_t bl = 0;
        if (next_field(&r, &f, &w, &v, &b, &bl) != 0)
            return -1;
        if (f == 1 && w == 0)
            res->width = (int)v;
        else if (f == 2 && w == 0)
            res->height = (int)v;
        else if (f == 3 && w == 2)
            copy_bytes(res->header, sizeof(res->header), &res->header_len, b, bl);
    }
    return 0;
}

static int parse_streaminfo(const uint8_t *d, size_t n, rp_msg *m)
{
    rd r = {d, d + n};
    while (r.p < r.end) {
        int f, w;
        uint64_t v = 0;
        const uint8_t *b = NULL;
        size_t bl = 0;
        if (next_field(&r, &f, &w, &v, &b, &bl) != 0)
            return -1;
        if (f == 1 && w == 2 && m->nres < RP_MAX_RES) {
            if (parse_resolution(b, bl, &m->res[m->nres]) != 0)
                return -1;
            m->nres++;
        } else if (f == 2 && w == 2) {
            copy_bytes(m->audio_header, sizeof(m->audio_header), &m->audio_header_len, b, bl);
        }
    }
    return 0;
}

static int parse_disconnect(const uint8_t *d, size_t n, rp_msg *m)
{
    rd r = {d, d + n};
    while (r.p < r.end) {
        int f, w;
        uint64_t v = 0;
        const uint8_t *b = NULL;
        size_t bl = 0;
        if (next_field(&r, &f, &w, &v, &b, &bl) != 0)
            return -1;
        if (f == 1 && w == 2) {
            size_t k = bl < sizeof(m->reason) - 1 ? bl : sizeof(m->reason) - 1;
            memcpy(m->reason, b, k);
            m->reason[k] = 0;
        }
    }
    return 0;
}

int rp_msg_parse(const uint8_t *in, size_t n, rp_msg *out)
{
    memset(out, 0, sizeof(*out));
    out->type = -1;
    rd r = {in, in + n};
    while (r.p < r.end) {
        int f, w;
        uint64_t v = 0;
        const uint8_t *b = NULL;
        size_t bl = 0;
        if (next_field(&r, &f, &w, &v, &b, &bl) != 0)
            return -1;
        if (f == 1 && w == 0)
            out->type = (int)v;
        else if (f == 3 && w == 2 && parse_bang(b, bl, out) != 0)
            return -1;
        else if (f == 10 && w == 2 && parse_disconnect(b, bl, out) != 0)
            return -1;
        else if (f == 15 && w == 2 && parse_streaminfo(b, bl, out) != 0)
            return -1;
    }
    return out->type >= 0 ? 0 : -1;
}

int rp_data_rumble(const uint8_t *in, size_t n, uint8_t *left, uint8_t *right)
{
    if (!in || n < 3)
        return -1;
    *left = in[1];
    *right = in[2];
    return 0;
}

int rp_data_triggers(const uint8_t *in, size_t n, rp_triggers *out)
{
    if (!in || n < 5 + 2 * RP_TRIGGER_EFFECT)
        return -1;
    out->type_left = in[1];
    out->type_right = in[2];
    memcpy(out->left, in + 5, RP_TRIGGER_EFFECT);
    memcpy(out->right, in + 5 + RP_TRIGGER_EFFECT, RP_TRIGGER_EFFECT);
    return 0;
}

static uint8_t level_of(uint64_t sum, size_t count)
{
    uint64_t v = sum * 2 * 255 / ((uint64_t)count * 32768);
    if (v < 2)
        return 0;
    return v >= 255 ? 255 : (uint8_t)v;
}

int rp_haptics_level(const uint8_t *pcm, size_t n, uint8_t *left, uint8_t *right)
{
    size_t frames = n / 4;
    if (!pcm || !frames || n % 4)
        return -1;
    uint64_t sl = 0, sr = 0;
    for (size_t i = 0; i < frames; i++) {
        int l = (int16_t)(pcm[i * 4] | pcm[i * 4 + 1] << 8);
        int r = (int16_t)(pcm[i * 4 + 2] | pcm[i * 4 + 3] << 8);
        sl += (uint64_t)(l < 0 ? -l : l);
        sr += (uint64_t)(r < 0 ? -r : r);
    }
    *left = level_of(sl, frames);
    *right = level_of(sr, frames);
    return 0;
}
