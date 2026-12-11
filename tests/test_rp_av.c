#include "../src/rp/rp_av.h"
#include "../src/rp/rp_fec.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;

#define CHECK(cond)                                                \
    do {                                                           \
        if (!(cond)) {                                             \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); \
            fails++;                                               \
        }                                                          \
    } while (0)

#define MAX_PKTS 600
#define PKT_CAP 2048
#define REC_FRAMES 16
#define REC_FRAME_CAP 65536
#define REC_AUDIO 256

static uint32_t rng_state = 0x12345678u;

static uint32_t rng(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

typedef struct {
    uint8_t frames[REC_FRAMES][REC_FRAME_CAP];
    size_t lens[REC_FRAMES];
    int keys[REC_FRAMES];
    int streams[REC_FRAMES];
    uint16_t indices[REC_FRAMES];
    int nframes;
    int video_calls;
    uint16_t lost_from[REC_FRAMES];
    uint16_t lost_to[REC_FRAMES];
    int nlost;
    uint16_t audio_tags[REC_AUDIO];
    int audio_haptics[REC_AUDIO];
    size_t audio_lens[REC_AUDIO];
    int naudio;
} recorder;

static void on_video(void *user, const uint8_t *frame, size_t n, int keyframe, int stream_index, uint16_t frame_index)
{
    recorder *r = user;
    r->video_calls++;
    if (r->nframes >= REC_FRAMES || n > REC_FRAME_CAP)
        return;
    memcpy(r->frames[r->nframes], frame, n);
    r->lens[r->nframes] = n;
    r->keys[r->nframes] = keyframe;
    r->streams[r->nframes] = stream_index;
    r->indices[r->nframes] = frame_index;
    r->nframes++;
}

static void on_audio(void *user, const uint8_t *data, size_t n, int haptics)
{
    recorder *r = user;
    if (r->naudio >= REC_AUDIO || n < 2)
        return;
    r->audio_tags[r->naudio] = (uint16_t)((data[0] << 8) | data[1]);
    r->audio_haptics[r->naudio] = haptics;
    r->audio_lens[r->naudio] = n;
    r->naudio++;
}

static void on_lost(void *user, uint16_t from, uint16_t to)
{
    recorder *r = user;
    if (r->nlost >= REC_FRAMES)
        return;
    r->lost_from[r->nlost] = from;
    r->lost_to[r->nlost] = to;
    r->nlost++;
}

static rp_av *new_av(recorder *r, int hevc)
{
    memset(r, 0, sizeof(*r));
    rp_av_cb cb = {r, on_video, on_audio, on_lost};
    return rp_av_new(&cb, hevc);
}

typedef struct {
    uint8_t data[MAX_PKTS][PKT_CAP];
    size_t lens[MAX_PKTS];
    int count;
} packet_set;

static size_t make_video(uint8_t *pkt, uint16_t packet_index, uint16_t frame_index, int unit, int total, int fec, int stream, int nalu_info,
                         const uint8_t *payload, size_t len)
{
    memset(pkt, 0, 1 + 0x17);
    pkt[0] = (uint8_t)(0x02 | (nalu_info ? 0x10 : 0));
    uint8_t *b = pkt + 1;
    put16(b, packet_index);
    put16(b + 2, frame_index);
    put32(b + 4, ((uint32_t)unit << 21) | ((uint32_t)(total - 1) << 10) | (uint32_t)fec);
    b[8] = 0x01;
    b[0x13] = (uint8_t)(stream << 5);
    size_t off = 0x14;
    if (nalu_info) {
        b[off] = 0xaa;
        b[off + 1] = 0xbb;
        b[off + 2] = 0xcc;
        off += 3;
    }
    memcpy(b + off, payload, len);
    return 1 + off + len;
}

static void build_frame(packet_set *ps, uint16_t *packet_index, uint16_t frame_index, const uint8_t *bits, size_t n, int k, int m, size_t unit_size,
                        int stream, int nalu_info)
{
    static uint8_t units[64][PKT_CAP];
    uint8_t *src[64], *par[64];
    size_t slice_len[64];
    size_t base = n / (size_t)k, extra = n % (size_t)k, pos = 0;
    for (int i = 0; i < k; i++) {
        slice_len[i] = base + ((size_t)i < extra ? 1 : 0);
        memset(units[i], 0, unit_size);
        put16(units[i], (uint16_t)(unit_size - 2 - slice_len[i]));
        memcpy(units[i] + 2, bits + pos, slice_len[i]);
        pos += slice_len[i];
        src[i] = units[i];
    }
    for (int i = 0; i < m; i++)
        par[i] = units[k + i];
    CHECK(rp_fec_encode((const uint8_t *const *)src, par, k, m, unit_size) == 0);
    for (int u = 0; u < k + m; u++) {
        size_t len = u < k ? 2 + slice_len[u] : unit_size;
        ps->lens[ps->count] = make_video(ps->data[ps->count], (*packet_index)++, frame_index, u, k + m, m, stream, nalu_info, units[u], len);
        ps->count++;
    }
}

static void fill_bits(uint8_t *bits, size_t n, int keyframe, int hevc)
{
    for (size_t i = 0; i < n; i++)
        bits[i] = (uint8_t)(rng() | 0x80);
    bits[0] = 0;
    bits[1] = 0;
    bits[2] = 0;
    bits[3] = 1;
    if (hevc)
        bits[4] = keyframe ? (uint8_t)(19 << 1) : (uint8_t)(1 << 1);
    else
        bits[4] = keyframe ? 0x65 : 0x41;
}

static void test_fec_roundtrip(void)
{
    static uint8_t buf[300][64], orig[300][64];
    for (int iter = 0; iter < 400; iter++) {
        int k = 1 + (int)(rng() % 24);
        int m = (int)(rng() % 12);
        if (iter % 50 == 0) {
            k = 1;
            m = 1 + (int)(rng() % 5);
        }
        if (iter == 7) {
            k = 200;
            m = 56;
        }
        size_t us = 1 + rng() % 64;
        uint8_t *units[300];
        for (int i = 0; i < k + m; i++)
            units[i] = buf[i];
        for (int i = 0; i < k; i++)
            for (size_t b = 0; b < us; b++)
                buf[i][b] = (uint8_t)rng();
        CHECK(rp_fec_encode((const uint8_t *const *)units, units + k, k, m, us) == 0);
        memcpy(orig, buf, sizeof(buf));
        int present[300];
        for (int i = 0; i < k + m; i++)
            present[i] = 1;
        int erase = m ? (int)(rng() % (unsigned)(m + 1)) : 0;
        for (int e = 0; e < erase;) {
            int i = (int)(rng() % (unsigned)(k + m));
            if (!present[i])
                continue;
            present[i] = 0;
            memset(buf[i], 0, us);
            e++;
        }
        CHECK(rp_fec_decode(units, present, k, m, us) == 0);
        for (int i = 0; i < k; i++)
            CHECK(memcmp(buf[i], orig[i], us) == 0);
        if (m + 1 <= k) {
            for (int i = 0; i < k + m; i++)
                present[i] = 1;
            for (int i = 0; i <= m; i++)
                present[i] = 0;
            CHECK(rp_fec_decode(units, present, k, m, us) == -1);
        }
    }
}

static void test_fec_edges(void)
{
    uint8_t a[8] = {1, 2, 3, 4, 5, 6, 7, 8}, p0[8], p1[8];
    uint8_t *units[3] = {a, p0, p1};
    CHECK(rp_fec_encode((const uint8_t *const *)units, units + 1, 1, 2, 8) == 0);
    int present[3] = {0, 0, 1};
    uint8_t want[8];
    memcpy(want, a, 8);
    memset(a, 0, 8);
    CHECK(rp_fec_decode(units, present, 1, 2, 8) == 0);
    CHECK(memcmp(a, want, 8) == 0);
    int none[3] = {0, 0, 0};
    CHECK(rp_fec_decode(units, none, 1, 2, 8) == -1);
    int all[3] = {1, 1, 1};
    CHECK(rp_fec_decode(units, all, 1, 2, 8) == 0);
    CHECK(rp_fec_decode(units, present, 0, 2, 8) == -1);
    CHECK(rp_fec_decode(units, present, 200, 57, 8) == -1);
    CHECK(rp_fec_decode(NULL, present, 1, 2, 8) == -1);
    CHECK(rp_fec_encode((const uint8_t *const *)units, units + 1, 1, -1, 8) == -1);
    uint8_t one = 0x53, par = 0;
    uint8_t *u2[2] = {&one, &par};
    CHECK(rp_fec_encode((const uint8_t *const *)u2, u2 + 1, 1, 1, 1) == 0);
    CHECK(par == one);
}

static void feed(rp_av *av, packet_set *ps, uint64_t now)
{
    for (int i = 0; i < ps->count; i++)
        CHECK(rp_av_packet(av, ps->data[i], ps->lens[i], now) == 0);
}

static packet_set ps;

static void test_video_basic(void)
{
    recorder *r = malloc(sizeof(*r));
    rp_av *av = new_av(r, 0);
    CHECK(av != NULL);
    static uint8_t bits0[3000], bits1[1500];
    fill_bits(bits0, sizeof(bits0), 1, 0);
    fill_bits(bits1, sizeof(bits1), 0, 0);
    uint16_t pi = 100;
    ps.count = 0;
    build_frame(&ps, &pi, 7, bits0, sizeof(bits0), 3, 1, 1100, 2, 0);
    build_frame(&ps, &pi, 8, bits1, sizeof(bits1), 2, 2, 800, 2, 0);
    feed(av, &ps, 1000);
    CHECK(r->nframes == 2);
    CHECK(r->lens[0] == sizeof(bits0) && memcmp(r->frames[0], bits0, sizeof(bits0)) == 0);
    CHECK(r->keys[0] == 1 && r->streams[0] == 2 && r->indices[0] == 7);
    CHECK(r->lens[1] == sizeof(bits1) && memcmp(r->frames[1], bits1, sizeof(bits1)) == 0);
    CHECK(r->keys[1] == 0 && r->indices[1] == 8);
    CHECK(r->nlost == 0);
    uint16_t rec = 0, lost = 9;
    rp_av_counts(av, &rec, &lost);
    CHECK(rec == 5 && lost == 0);
    rp_av_counts(av, &rec, &lost);
    CHECK(rec == 0 && lost == 0);
    rp_av_free(av);
    free(r);
}

static void test_video_fec_recovery(void)
{
    recorder *r = malloc(sizeof(*r));
    rp_av *av = new_av(r, 0);
    static uint8_t bits[4000];
    fill_bits(bits, sizeof(bits), 1, 0);
    uint16_t pi = 65530;
    ps.count = 0;
    build_frame(&ps, &pi, 65535, bits, sizeof(bits), 4, 2, 1100, 0, 0);
    build_frame(&ps, &pi, 0, bits, 1000, 2, 1, 600, 1, 0);
    uint64_t now = 50;
    for (int i = 0; i < ps.count; i++) {
        if (i == 1 || i == 3 || i == 7)
            continue;
        CHECK(rp_av_packet(av, ps.data[i], ps.lens[i], now) == 0);
    }
    for (uint64_t t = now + 20; t <= now + 100; t += 20)
        rp_av_tick(av, t);
    CHECK(r->nframes == 2);
    CHECK(r->lens[0] == sizeof(bits) && memcmp(r->frames[0], bits, sizeof(bits)) == 0);
    CHECK(r->indices[0] == 65535 && r->keys[0] == 1);
    CHECK(r->lens[1] == 1000 && memcmp(r->frames[1], bits, 1000) == 0);
    CHECK(r->indices[1] == 0 && r->streams[1] == 1);
    CHECK(r->nlost == 0);
    uint16_t rec, lost;
    rp_av_counts(av, &rec, &lost);
    CHECK(rec == 6 && lost == 0);
    rp_av_free(av);
    free(r);
}

static void test_video_out_of_order(void)
{
    recorder *r = malloc(sizeof(*r));
    rp_av *av = new_av(r, 0);
    static uint8_t bits0[2500], bits1[2500], bits2[900];
    fill_bits(bits0, sizeof(bits0), 1, 0);
    fill_bits(bits1, sizeof(bits1), 0, 0);
    fill_bits(bits2, sizeof(bits2), 0, 0);
    uint16_t pi = 0;
    ps.count = 0;
    build_frame(&ps, &pi, 1, bits0, sizeof(bits0), 3, 0, 900, 0, 0);
    build_frame(&ps, &pi, 2, bits1, sizeof(bits1), 3, 0, 900, 0, 0);
    build_frame(&ps, &pi, 3, bits2, sizeof(bits2), 1, 0, 1000, 0, 0);
    int order[7] = {0, 2, 1, 4, 3, 6, 5};
    for (int i = 0; i < 7; i++)
        CHECK(rp_av_packet(av, ps.data[order[i]], ps.lens[order[i]], 10 + (uint64_t)i) == 0);
    CHECK(rp_av_packet(av, ps.data[2], ps.lens[2], 20) == 0);
    CHECK(r->nframes == 3);
    CHECK(r->lens[0] == sizeof(bits0) && memcmp(r->frames[0], bits0, sizeof(bits0)) == 0);
    CHECK(r->lens[1] == sizeof(bits1) && memcmp(r->frames[1], bits1, sizeof(bits1)) == 0);
    CHECK(r->lens[2] == sizeof(bits2) && memcmp(r->frames[2], bits2, sizeof(bits2)) == 0);
    CHECK(r->nlost == 0);
    rp_av_free(av);
    free(r);
}

static void test_video_lost_frame(void)
{
    recorder *r = malloc(sizeof(*r));
    rp_av *av = new_av(r, 0);
    static uint8_t bits[1200];
    fill_bits(bits, sizeof(bits), 0, 0);
    uint16_t pi = 500;
    ps.count = 0;
    build_frame(&ps, &pi, 10, bits, sizeof(bits), 2, 1, 700, 0, 0);
    build_frame(&ps, &pi, 11, bits, sizeof(bits), 2, 1, 700, 0, 0);
    build_frame(&ps, &pi, 12, bits, sizeof(bits), 2, 1, 700, 0, 0);
    build_frame(&ps, &pi, 13, bits, sizeof(bits), 2, 1, 700, 0, 0);
    build_frame(&ps, &pi, 14, bits, sizeof(bits), 2, 1, 700, 0, 0);
    for (int i = 0; i < 3; i++)
        CHECK(rp_av_packet(av, ps.data[i], ps.lens[i], 100) == 0);
    for (int i = 6; i < 9; i++)
        CHECK(rp_av_packet(av, ps.data[i], ps.lens[i], 101) == 0);
    CHECK(r->nframes == 1);
    rp_av_tick(av, 110);
    CHECK(r->nframes == 1);
    rp_av_tick(av, 117);
    CHECK(r->nframes == 2);
    CHECK(r->nlost == 1 && r->lost_from[0] == 11 && r->lost_to[0] == 11);
    CHECK(r->indices[1] == 12);
    CHECK(rp_av_packet(av, ps.data[3], ps.lens[3], 118) == 0);
    CHECK(r->nframes == 2);
    CHECK(rp_av_packet(av, ps.data[11], ps.lens[11], 120) == 0);
    CHECK(rp_av_packet(av, ps.data[10], ps.lens[10], 121) == 0);
    CHECK(rp_av_packet(av, ps.data[13], ps.lens[13], 122) == 0);
    rp_av_tick(av, 140);
    CHECK(r->nlost == 1);
    CHECK(r->nframes == 3 && r->indices[2] == 13);
    CHECK(rp_av_packet(av, ps.data[12], ps.lens[12], 141) == 0);
    CHECK(rp_av_packet(av, ps.data[14], ps.lens[14], 142) == 0);
    CHECK(r->nframes == 4 && r->indices[3] == 14);
    CHECK(r->lens[2] == sizeof(bits) && memcmp(r->frames[2], bits, sizeof(bits)) == 0);
    rp_av_free(av);
    free(r);
}

static void test_video_reorder_limit(void)
{
    recorder *r = malloc(sizeof(*r));
    rp_av *av = new_av(r, 0);
    static uint8_t bits[200];
    fill_bits(bits, sizeof(bits), 0, 0);
    uint16_t pi = 0;
    ps.count = 0;
    for (int f = 0; f < 70; f++)
        build_frame(&ps, &pi, (uint16_t)(f + 1), bits, sizeof(bits), 1, 0, 300, 0, 0);
    CHECK(rp_av_packet(av, ps.data[0], ps.lens[0], 0) == 0);
    for (int i = 2; i < 65; i++)
        CHECK(rp_av_packet(av, ps.data[i], ps.lens[i], 0) == 0);
    CHECK(r->nframes == 1);
    CHECK(rp_av_packet(av, ps.data[65], ps.lens[65], 0) == 0);
    CHECK(r->video_calls == 1 + 64 && r->nlost == 1 && r->lost_from[0] == 2);
    rp_av_free(av);
    free(r);
}

static void test_video_jump(void)
{
    recorder *r = malloc(sizeof(*r));
    rp_av *av = new_av(r, 0);
    static uint8_t bits[200];
    fill_bits(bits, sizeof(bits), 0, 0);
    uint16_t pi = 0;
    ps.count = 0;
    build_frame(&ps, &pi, 1, bits, sizeof(bits), 1, 0, 300, 0, 0);
    build_frame(&ps, &pi, 2, bits, sizeof(bits), 1, 0, 300, 0, 0);
    pi = 5000;
    build_frame(&ps, &pi, 3, bits, sizeof(bits), 1, 0, 300, 0, 0);
    CHECK(rp_av_packet(av, ps.data[0], ps.lens[0], 0) == 0);
    CHECK(rp_av_packet(av, ps.data[2], ps.lens[2], 1) == 0);
    CHECK(r->nframes == 2 && r->indices[1] == 3);
    CHECK(r->nlost == 1 && r->lost_from[0] == 2 && r->lost_to[0] == 2);
    CHECK(rp_av_packet(av, ps.data[1], ps.lens[1], 2) == 0);
    CHECK(r->nframes == 2);
    rp_av_free(av);
    free(r);
}

static void test_video_unrecoverable(void)
{
    recorder *r = malloc(sizeof(*r));
    rp_av *av = new_av(r, 0);
    static uint8_t bits[2000];
    fill_bits(bits, sizeof(bits), 0, 0);
    uint16_t pi = 0;
    ps.count = 0;
    build_frame(&ps, &pi, 5, bits, sizeof(bits), 4, 1, 600, 0, 0);
    build_frame(&ps, &pi, 6, bits, sizeof(bits), 4, 1, 600, 0, 0);
    for (int i = 0; i < ps.count; i++)
        if (i != 1 && i != 2)
            CHECK(rp_av_packet(av, ps.data[i], ps.lens[i], 0) == 0);
    rp_av_tick(av, 100);
    CHECK(r->nlost == 1 && r->lost_from[0] == 5 && r->lost_to[0] == 5);
    CHECK(r->nframes == 1 && r->indices[0] == 6);
    uint16_t rec, lost;
    rp_av_counts(av, &rec, &lost);
    CHECK(rec == 7 && lost == 0);
    rp_av_free(av);
    free(r);
}

static void test_keyframes(void)
{
    recorder *r = malloc(sizeof(*r));
    rp_av *av = new_av(r, 1);
    static uint8_t key[600], delta[600], aud[600];
    fill_bits(key, sizeof(key), 1, 1);
    fill_bits(delta, sizeof(delta), 0, 1);
    fill_bits(aud, sizeof(aud), 0, 1);
    const uint8_t aud_prefix[] = {0, 0, 0, 1, 0x46, 0x01, 0x50, 0, 0, 1, 0x2a, 0x01};
    memcpy(aud, aud_prefix, sizeof(aud_prefix));
    uint16_t pi = 0;
    ps.count = 0;
    build_frame(&ps, &pi, 1, key, sizeof(key), 1, 0, 700, 0, 0);
    build_frame(&ps, &pi, 2, delta, sizeof(delta), 1, 0, 700, 0, 0);
    build_frame(&ps, &pi, 3, aud, sizeof(aud), 1, 0, 700, 0, 0);
    feed(av, &ps, 0);
    CHECK(r->nframes == 3);
    CHECK(r->keys[0] == 1 && r->keys[1] == 0 && r->keys[2] == 1);
    rp_av_free(av);

    av = new_av(r, 0);
    static uint8_t h264[600];
    fill_bits(h264, sizeof(h264), 0, 0);
    const uint8_t h264_prefix[] = {0, 0, 0, 1, 0x09, 0xf0, 0, 0, 0, 1, 0x67, 0x42, 0, 0, 1, 0x68, 0xce, 0, 0, 1, 0x65};
    memcpy(h264, h264_prefix, sizeof(h264_prefix));
    pi = 0;
    ps.count = 0;
    build_frame(&ps, &pi, 1, h264, sizeof(h264), 1, 0, 700, 0, 0);
    build_frame(&ps, &pi, 2, key, sizeof(key), 1, 0, 700, 0, 0);
    feed(av, &ps, 0);
    CHECK(r->nframes == 2 && r->keys[0] == 1 && r->keys[1] == 0);
    rp_av_free(av);
    free(r);
}

static void test_nalu_info(void)
{
    recorder *r = malloc(sizeof(*r));
    rp_av *av = new_av(r, 0);
    static uint8_t bits[1500];
    fill_bits(bits, sizeof(bits), 1, 0);
    uint16_t pi = 40;
    ps.count = 0;
    build_frame(&ps, &pi, 9, bits, sizeof(bits), 2, 1, 900, 3, 1);
    CHECK(ps.data[0][0] == 0x12);
    for (int i = 1; i < ps.count; i++)
        CHECK(rp_av_packet(av, ps.data[i], ps.lens[i], 0) == 0);
    CHECK(r->nframes == 0);
    rp_av_tick(av, 100);
    CHECK(r->nframes == 1 && r->lens[0] == sizeof(bits) && memcmp(r->frames[0], bits, sizeof(bits)) == 0);
    CHECK(r->streams[0] == 3 && r->keys[0] == 1);
    rp_av_free(av);
    free(r);
}

static size_t make_audio(uint8_t *pkt, uint16_t packet_index, uint16_t frame_index, int source, int fec, int unit_size, int haptics, int nalu_info,
                         uint8_t codec)
{
    memset(pkt, 0, 1 + 0x17);
    pkt[0] = (uint8_t)(0x03 | (nalu_info ? 0x10 : 0));
    uint8_t *b = pkt + 1;
    put16(b, packet_index);
    put16(b + 2, frame_index);
    put32(b + 4, ((uint32_t)(source + fec - 1) << 16) | ((uint32_t)unit_size << 8) | ((uint32_t)fec << 4) | (uint32_t)source);
    b[8] = codec;
    size_t off = 0x12 + (nalu_info ? 3 : 0);
    b[off++] = haptics ? 0x02 : 0x00;
    uint8_t *payload = b + off;
    for (int i = 0; i < source + fec; i++) {
        uint16_t frame = i < source ? (uint16_t)(frame_index + i) : (uint16_t)(frame_index - fec + (i - source));
        uint8_t *u = payload + i * unit_size;
        memset(u, 0x5a, (size_t)unit_size);
        put16(u, (uint16_t)(frame | (haptics ? 0x8000 : 0)));
    }
    return 1 + off + (size_t)((source + fec) * unit_size);
}

static void test_audio(void)
{
    recorder *r = malloc(sizeof(*r));
    rp_av *av = new_av(r, 0);
    uint8_t pkt[1024];
    size_t n;
    for (uint16_t f = 10; f <= 15; f++) {
        if (f == 12 || f == 13)
            continue;
        n = make_audio(pkt, (uint16_t)(f - 9), f, 1, 2, 40, 0, f == 14, 0x05);
        CHECK(rp_av_packet(av, pkt, n, f) == 0);
    }
    uint16_t want[] = {8, 9, 10, 11, 12, 13, 14, 15};
    CHECK(r->naudio == 8);
    for (int i = 0; i < 8 && i < r->naudio; i++) {
        CHECK(r->audio_tags[i] == want[i]);
        CHECK(r->audio_haptics[i] == 0 && r->audio_lens[i] == 40);
    }
    n = make_audio(pkt, 6, 14, 1, 2, 40, 0, 0, 0x05);
    CHECK(rp_av_packet(av, pkt, n, 20) == 0);
    CHECK(r->naudio == 8);
    uint16_t rec, lost;
    rp_av_counts(av, &rec, &lost);
    CHECK(rec == 4 && lost == 0);

    int before = r->naudio;
    for (uint16_t f = 30; f <= 32; f++) {
        n = make_audio(pkt, (uint16_t)(100 + f), f, 1, 1, 120, 1, 0, 0x00);
        CHECK(rp_av_packet(av, pkt, n, f) == 0);
    }
    n = make_audio(pkt, 140, 31, 1, 1, 120, 1, 0, 0x00);
    CHECK(rp_av_packet(av, pkt, n, 40) == 0);
    CHECK(r->naudio == before + 4);
    uint16_t hwant[] = {0x8000 | 29, 0x8000 | 30, 0x8000 | 31, 0x8000 | 32};
    for (int i = 0; i < 4 && before + i < r->naudio; i++) {
        CHECK(r->audio_tags[before + i] == hwant[i]);
        CHECK(r->audio_haptics[before + i] == 1 && r->audio_lens[before + i] == 120);
    }
    before = r->naudio;
    n = make_audio(pkt, 200, 50, 1, 0, 40, 0, 0, 0x07);
    CHECK(rp_av_packet(av, pkt, n, 50) == 0);
    CHECK(r->naudio == before);
    rp_av_free(av);

    av = new_av(r, 0);
    n = make_audio(pkt, 1, 1, 1, 2, 40, 0, 0, 0x05);
    CHECK(rp_av_packet(av, pkt, n, 0) == 0);
    CHECK(r->naudio == 1 && r->audio_tags[0] == 1);
    n = make_audio(pkt, 2, 2, 1, 2, 40, 0, 0, 0x05);
    CHECK(rp_av_packet(av, pkt, n, 0) == 0);
    CHECK(r->naudio == 2 && r->audio_tags[1] == 2);
    n = make_audio(pkt, 3, 3, 1, 2, 40, 0, 0, 0x05);
    CHECK(rp_av_packet(av, pkt, n, 0) == 0);
    CHECK(r->naudio == 3 && r->audio_tags[2] == 3);

    for (uint16_t p = 10; p < 30; p++) {
        if (p % 5 == 0)
            continue;
        n = make_audio(pkt, p, (uint16_t)(p + 100), 1, 0, 40, 0, 0, 0x05);
        CHECK(rp_av_packet(av, pkt, n, 0) == 0);
        CHECK(rp_av_packet(av, pkt, n, 0) == 0);
    }
    rp_av_counts(av, &rec, &lost);
    CHECK(rec == 3 + 16);
    CHECK(lost == 1);
    rp_av_free(av);
    free(r);
}

static void test_counts_cap(void)
{
    recorder *r = malloc(sizeof(*r));
    rp_av *av = new_av(r, 0);
    uint8_t pkt[256];
    size_t n;
    for (int i = 0; i < 40; i++) {
        n = make_audio(pkt, (uint16_t)(i * 3), (uint16_t)(1000 + i), 1, 0, 40, 0, 0, 0x05);
        CHECK(rp_av_packet(av, pkt, n, 0) == 0);
    }
    uint16_t rec, lost;
    rp_av_counts(av, &rec, &lost);
    CHECK(rec == 40);
    CHECK(lost == (40 + 77) / 20);
    rp_av_free(av);
    free(r);
}

static void test_malformed(void)
{
    recorder *r = malloc(sizeof(*r));
    rp_av *av = new_av(r, 0);
    uint8_t pkt[PKT_CAP];
    uint8_t payload[64];
    memset(payload, 0, sizeof(payload));
    put16(payload, 0);
    payload[2] = 0;
    payload[3] = 0;
    payload[4] = 1;
    payload[5] = 0x65;
    size_t n = make_video(pkt, 1, 1, 0, 1, 0, 0, 0, payload, 8);
    for (size_t len = 0; len < 1 + 0x18; len++)
        CHECK(rp_av_packet(av, pkt, len, 0) == -1);
    n = make_video(pkt, 1, 1, 0, 1, 0, 0, 1, payload, 8);
    for (size_t len = 0; len < 1 + 0x18; len++)
        CHECK(rp_av_packet(av, pkt, len, 0) == -1);
    CHECK(rp_av_packet(av, NULL, 10, 0) == -1);
    CHECK(rp_av_packet(NULL, pkt, n, 0) == -1);
    n = make_video(pkt, 1, 1, 5, 3, 0, 0, 0, payload, 8);
    CHECK(rp_av_packet(av, pkt, n, 0) == -1);
    n = make_video(pkt, 1, 1, 0, 3, 3, 0, 0, payload, 8);
    CHECK(rp_av_packet(av, pkt, n, 0) == -1);
    n = make_video(pkt, 1, 1, 0, 2, 1000, 0, 0, payload, 8);
    CHECK(rp_av_packet(av, pkt, n, 0) == -1);
    put16(payload, 0xffff);
    n = make_video(pkt, 1, 1, 0, 2048, 0, 0, 0, payload, 8);
    CHECK(rp_av_packet(av, pkt, n, 0) == -1);
    n = make_video(pkt, 1, 1, 2047, 2048, 1, 0, 0, payload, 8);
    CHECK(rp_av_packet(av, pkt, n, 0) == 0);
    put16(payload, 0);
    pkt[0] = 0x07;
    CHECK(rp_av_packet(av, pkt, n, 0) == -1);
    static uint8_t big[8192];
    memset(big, 0, sizeof(big));
    n = make_video(big, 1, 1, 0, 1, 0, 0, 0, payload, 8);
    CHECK(rp_av_packet(av, big, 5000, 0) == -1);

    n = make_audio(pkt, 1, 1, 1, 1, 40, 0, 0, 0x05);
    for (size_t len = 0; len < n; len++)
        CHECK(rp_av_packet(av, pkt, len, 0) == -1);
    CHECK(rp_av_packet(av, pkt, n + 1, 0) == -1);
    n = make_audio(pkt, 1, 1, 1, 1, 40, 0, 1, 0x05);
    CHECK(rp_av_packet(av, pkt, n, 0) == 0);
    for (size_t len = 0; len < 1 + 0x14; len++)
        CHECK(rp_av_packet(av, pkt, len, 0) == -1);
    n = make_audio(pkt, 1, 1, 0, 0, 40, 0, 0, 0x05);
    CHECK(rp_av_packet(av, pkt, n + 4, 0) == -1);
    n = make_audio(pkt, 1, 1, 1, 0, 40, 0, 0, 0x05);
    put32(pkt + 5, (29u << 16) | (255u << 8) | (15u << 4) | 15u);
    CHECK(rp_av_packet(av, pkt, n, 0) == -1);
    n = make_audio(pkt, 1, 1, 2, 0, 0, 0, 0, 0x05);
    CHECK(rp_av_packet(av, pkt, n + 2, 0) == -1);
    rp_av_free(av);

    av = new_av(r, 1);
    static uint8_t fuzz[PKT_CAP];
    uint64_t now = 0;
    for (int iter = 0; iter < 60000; iter++) {
        size_t len = rng() % 1600;
        for (size_t i = 0; i < len; i++)
            fuzz[i] = (uint8_t)rng();
        if (len) {
            fuzz[0] = (uint8_t)((rng() & 1 ? 0x02 : 0x03) | (rng() & 0x10));
            if (len > 8 && rng() % 2) {
                uint32_t d = rng();
                if (rng() % 2)
                    d = (d & ~(uint32_t)0x3ff) | (rng() % 3);
                if (rng() % 2)
                    d = (d & ~((uint32_t)0x7ff << 10)) | ((uint32_t)(rng() % 8) << 10);
                put32(fuzz + 5, d);
            }
            if (len > 0x1a && rng() % 2)
                fuzz[1 + 0x14 + (fuzz[0] & 0x10 ? 3 : 0)] = 0;
            if (rng() % 4 == 0)
                put16(fuzz + 3, (uint16_t)(iter / 8));
            if (rng() % 4 == 0)
                put16(fuzz + 1, (uint16_t)iter);
        }
        now += rng() % 4;
        int rc = rp_av_packet(av, fuzz, len, now);
        CHECK(rc == 0 || rc == -1);
        if (iter % 97 == 0)
            rp_av_tick(av, now);
        if (iter % 211 == 0)
            rp_av_counts(av, NULL, NULL);
    }
    rp_av_counts(av, NULL, NULL);
    rp_av_tick(NULL, 0);
    rp_av_counts(NULL, NULL, NULL);
    rp_av_free(av);
    rp_av_free(NULL);

    av = new_av(r, 0);
    static uint8_t bits[2000];
    fill_bits(bits, sizeof(bits), 1, 0);
    uint16_t pi = 0;
    ps.count = 0;
    build_frame(&ps, &pi, 1, bits, sizeof(bits), 3, 1, 800, 0, 0);
    uint8_t bad[PKT_CAP];
    memcpy(bad, ps.data[1], ps.lens[1]);
    put16(bad + 1 + 0x14, 5);
    CHECK(rp_av_packet(av, ps.data[0], ps.lens[0], 0) == 0);
    CHECK(rp_av_packet(av, bad, ps.lens[1], 0) == 0);
    CHECK(rp_av_packet(av, ps.data[2], ps.lens[2], 0) == 0);
    CHECK(rp_av_packet(av, ps.data[3], ps.lens[3], 0) == 0);
    CHECK(r->nframes == 1 && r->lens[0] == sizeof(bits) && memcmp(r->frames[0], bits, sizeof(bits)) == 0);
    rp_av_free(av);
    free(r);
}

int main(void)
{
    test_fec_roundtrip();
    test_fec_edges();
    test_video_basic();
    test_video_fec_recovery();
    test_video_out_of_order();
    test_video_lost_frame();
    test_video_reorder_limit();
    test_video_jump();
    test_video_unrecoverable();
    test_keyframes();
    test_nalu_info();
    test_audio();
    test_counts_cap();
    test_malformed();
    printf("rp av tests: %s\n", fails ? "FAILED" : "passed");
    return fails ? 1 : 0;
}
