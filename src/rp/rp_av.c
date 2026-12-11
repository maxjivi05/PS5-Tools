#include "rp_av.h"
#include "rp_fec.h"

#include <stdlib.h>
#include <string.h>

#define RP_AV_MAX_FRAME ((size_t)4 << 20)
#define RP_AV_MAX_UNITS 2048
#define RP_AV_REORDER_SLOTS 128
#define RP_AV_REORDER_LIMIT 64
#define RP_AV_REORDER_WAIT_MS 16
#define RP_AV_MAX_DATAGRAM 4096
#define RP_AV_WINDOW 64
#define RP_AV_CODEC_OPUS 0x05
#define RP_AV_FLAG_HAPTICS 0x02
#define RP_AV_VIDEO_MIN 0x18
#define RP_AV_AUDIO_MIN 0x14
#define RP_AV_VIDEO_HEADER 0x14
#define RP_AV_AUDIO_HEADER 0x12
#define RP_AV_NALU_INFO_BYTES 3
#define RP_AV_LOST_CAP_DIVISOR 20

enum { RP_AV_KIND_VIDEO = 2, RP_AV_KIND_AUDIO = 3 };

typedef struct {
    int kind;
    int haptics;
    uint16_t packet_index;
    uint16_t frame_index;
    uint32_t dword2;
    uint8_t codec;
    int stream_index;
    const uint8_t *payload;
    size_t payload_len;
} rp_av_header;

typedef struct {
    int unit;
    int total;
    int k;
    int m;
} rp_av_video_shape;

typedef struct {
    int valid;
    uint16_t newest;
    uint64_t seen;
} rp_av_window;

typedef struct {
    size_t len;
    uint8_t data[RP_AV_MAX_DATAGRAM];
} rp_av_slot;

struct rp_av {
    rp_av_cb cb;
    int hevc;

    int reorder_started;
    uint16_t expected;
    int buffered;
    uint64_t gap_since;
    rp_av_slot slots[RP_AV_REORDER_SLOTS];

    int frame_active;
    int have_last_frame;
    uint16_t frame_index;
    uint16_t last_frame;
    int total;
    int k;
    int m;
    int held;
    int sources_held;
    int highest_unit;
    int stream_index;
    size_t unit_size;
    uint8_t present[RP_AV_MAX_UNITS];
    size_t unit_len[RP_AV_MAX_UNITS];
    uint8_t *store;
    uint8_t *out;

    rp_av_window sound;
    rp_av_window haptic;

    rp_av_window audio_packets;
    int audio_have_range;
    uint16_t audio_first;
    int audio_min;
    int audio_max;
    uint32_t audio_received;
    uint32_t video_received;
    uint32_t video_lost;
};

static uint16_t rp_av_be16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

static uint32_t rp_av_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static int rp_av_seq_diff(uint16_t a, uint16_t b)
{
    return (int16_t)(uint16_t)(a - b);
}

static int rp_av_parse(const uint8_t *pkt, size_t n, rp_av_header *h)
{
    if (!pkt || n < 1)
        return -1;
    const uint8_t *body = pkt + 1;
    size_t len = n - 1;
    int kind = pkt[0] & 0x0f;
    int nalu_info = (pkt[0] & 0x10) != 0;
    size_t off;
    if (kind == RP_AV_KIND_VIDEO) {
        if (len < RP_AV_VIDEO_MIN)
            return -1;
        off = RP_AV_VIDEO_HEADER;
    } else if (kind == RP_AV_KIND_AUDIO) {
        if (len < RP_AV_AUDIO_MIN)
            return -1;
        off = RP_AV_AUDIO_HEADER;
    } else {
        return -1;
    }
    if (nalu_info)
        off += RP_AV_NALU_INFO_BYTES;
    h->haptics = 0;
    if (kind == RP_AV_KIND_AUDIO) {
        if (off >= len)
            return -1;
        h->haptics = body[off] == RP_AV_FLAG_HAPTICS;
        off++;
    }
    if (off > len)
        return -1;
    h->kind = kind;
    h->packet_index = rp_av_be16(body);
    h->frame_index = rp_av_be16(body + 2);
    h->dword2 = rp_av_be32(body + 4);
    h->codec = body[8];
    h->stream_index = kind == RP_AV_KIND_VIDEO ? body[0x13] >> 5 : 0;
    h->payload = body + off;
    h->payload_len = len - off;
    return 0;
}

static int rp_av_video_shape_of(const rp_av_header *h, rp_av_video_shape *s)
{
    uint32_t d = h->dword2;
    s->unit = (int)((d >> 21) & 0x7ff);
    s->total = (int)((d >> 10) & 0x7ff) + 1;
    int fec = (int)(d & 0x3ff);
    s->m = fec < s->total ? fec : s->total;
    s->k = s->total - s->m;
    if (s->unit >= s->total || s->k < 1)
        return -1;
    size_t full = h->payload_len;
    if (s->unit < s->k) {
        if (h->payload_len < 2)
            return -1;
        full += rp_av_be16(h->payload);
    }
    if (full < 2 || full > RP_AV_MAX_FRAME / (size_t)s->total)
        return -1;
    return 0;
}

static int rp_av_window_accept(rp_av_window *w, uint16_t idx)
{
    if (!w->valid) {
        w->valid = 1;
        w->newest = idx;
        w->seen = 1;
        return 1;
    }
    int d = rp_av_seq_diff(idx, w->newest);
    if (d > 0) {
        w->seen = d >= RP_AV_WINDOW ? 0 : w->seen << d;
        w->seen |= 1;
        w->newest = idx;
        return 1;
    }
    int back = -d;
    if (back >= RP_AV_WINDOW)
        return 0;
    uint64_t bit = (uint64_t)1 << back;
    if (w->seen & bit)
        return 0;
    w->seen |= bit;
    return 1;
}

static int rp_av_window_accept_newer(rp_av_window *w, uint16_t idx)
{
    if (w->valid && rp_av_seq_diff(idx, w->newest) <= 0)
        return 0;
    w->valid = 1;
    w->newest = idx;
    w->seen = 1;
    return 1;
}

static void rp_av_report_lost(rp_av *av, uint16_t from, uint16_t to)
{
    if (av->cb.lost)
        av->cb.lost(av->cb.user, from, to);
}

static uint32_t rp_av_sat_add(uint32_t a, uint32_t b)
{
    return a > UINT32_MAX - b ? UINT32_MAX : a + b;
}

static int rp_av_nal_is_key(uint8_t header, int hevc, int *vcl)
{
    if (hevc) {
        int type = (header >> 1) & 0x3f;
        *vcl = type < 32;
        return type >= 16 && type <= 21;
    }
    int type = header & 0x1f;
    *vcl = type >= 1 && type <= 5;
    return type == 5;
}

static int rp_av_is_keyframe(const uint8_t *d, size_t n, int hevc)
{
    int found_start = 0;
    int vcl;
    for (size_t i = 0; i + 3 < n; i++) {
        if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1) {
            found_start = 1;
            int key = rp_av_nal_is_key(d[i + 3], hevc, &vcl);
            if (vcl)
                return key;
            i += 2;
        }
    }
    if (!found_start && n)
        return rp_av_nal_is_key(d[0], hevc, &vcl);
    return 0;
}

static int rp_av_frame_rebuild(rp_av *av)
{
    if (av->held < av->k || av->total > RP_FEC_MAX_UNITS)
        return -1;
    uint8_t *units[RP_FEC_MAX_UNITS];
    int present[RP_FEC_MAX_UNITS];
    for (int u = 0; u < av->total; u++) {
        units[u] = av->store + (size_t)u * av->unit_size;
        present[u] = av->present[u];
        if (!present[u])
            memset(units[u], 0, av->unit_size);
    }
    if (rp_fec_decode(units, present, av->k, av->m, av->unit_size) != 0)
        return -1;
    for (int u = 0; u < av->k; u++) {
        if (present[u])
            continue;
        size_t padding = rp_av_be16(units[u]);
        if (padding + 2 > av->unit_size)
            return -1;
        av->unit_len[u] = av->unit_size - padding;
    }
    return 0;
}

static void rp_av_frame_finish(rp_av *av)
{
    av->frame_active = 0;
    av->video_received = rp_av_sat_add(av->video_received, (uint32_t)av->held);
    av->video_lost = rp_av_sat_add(av->video_lost, (uint32_t)(av->highest_unit + 1 - av->held));
    if (av->sources_held < av->k && rp_av_frame_rebuild(av) != 0) {
        rp_av_report_lost(av, av->frame_index, av->frame_index);
        return;
    }
    size_t out_len = 0;
    for (int u = 0; u < av->k; u++) {
        size_t body = av->unit_len[u] - 2;
        memcpy(av->out + out_len, av->store + (size_t)u * av->unit_size + 2, body);
        out_len += body;
    }
    if (out_len && av->cb.video)
        av->cb.video(av->cb.user, av->out, out_len, rp_av_is_keyframe(av->out, out_len, av->hevc), av->stream_index, av->frame_index);
}

static void rp_av_frame_start(rp_av *av, const rp_av_header *h, const rp_av_video_shape *s)
{
    av->frame_active = 1;
    av->have_last_frame = 1;
    av->last_frame = h->frame_index;
    av->frame_index = h->frame_index;
    av->total = s->total;
    av->k = s->k;
    av->m = s->m;
    av->held = 0;
    av->sources_held = 0;
    av->highest_unit = -1;
    av->unit_size = 0;
    av->stream_index = h->stream_index;
    memset(av->present, 0, (size_t)s->total);
}

static void rp_av_frame_add(rp_av *av, const rp_av_header *h, const rp_av_video_shape *s)
{
    if (s->total != av->total || s->m != av->m || av->present[s->unit])
        return;
    size_t len = h->payload_len;
    size_t full = len;
    if (s->unit < av->k)
        full += rp_av_be16(h->payload);
    if (!av->unit_size)
        av->unit_size = full;
    else if (full != av->unit_size)
        return;
    uint8_t *dst = av->store + (size_t)s->unit * av->unit_size;
    memcpy(dst, h->payload, len);
    memset(dst + len, 0, av->unit_size - len);
    av->unit_len[s->unit] = len;
    av->present[s->unit] = 1;
    av->held++;
    if (s->unit > av->highest_unit)
        av->highest_unit = s->unit;
    if (s->unit < av->k)
        av->sources_held++;
    if (av->held >= av->k || s->unit == av->total - 1)
        rp_av_frame_finish(av);
}

static void rp_av_video_process(rp_av *av, const uint8_t *pkt, size_t n)
{
    rp_av_header h;
    rp_av_video_shape s;
    if (rp_av_parse(pkt, n, &h) != 0 || h.kind != RP_AV_KIND_VIDEO || rp_av_video_shape_of(&h, &s) != 0)
        return;
    if (av->frame_active && h.frame_index == av->frame_index) {
        rp_av_frame_add(av, &h, &s);
        return;
    }
    if (av->have_last_frame && rp_av_seq_diff(h.frame_index, av->last_frame) <= 0)
        return;
    if (av->frame_active)
        rp_av_frame_finish(av);
    uint16_t next = (uint16_t)(av->last_frame + 1);
    if (av->have_last_frame && h.frame_index != next)
        rp_av_report_lost(av, next, (uint16_t)(h.frame_index - 1));
    rp_av_frame_start(av, &h, &s);
    rp_av_frame_add(av, &h, &s);
}

static void rp_av_reorder_step(rp_av *av)
{
    rp_av_slot *slot = &av->slots[av->expected % RP_AV_REORDER_SLOTS];
    if (slot->len) {
        size_t len = slot->len;
        slot->len = 0;
        av->buffered--;
        rp_av_video_process(av, slot->data, len);
    }
    av->expected++;
}

static void rp_av_reorder_drain(rp_av *av)
{
    while (av->buffered && av->slots[av->expected % RP_AV_REORDER_SLOTS].len)
        rp_av_reorder_step(av);
}

static void rp_av_reorder_skip(rp_av *av, uint64_t now_ms)
{
    while (av->buffered && !av->slots[av->expected % RP_AV_REORDER_SLOTS].len)
        av->expected++;
    rp_av_reorder_drain(av);
    if (av->buffered)
        av->gap_since = now_ms;
}

static void rp_av_reorder_timeout(rp_av *av, uint64_t now_ms)
{
    if (av->buffered && (now_ms < av->gap_since || now_ms - av->gap_since >= RP_AV_REORDER_WAIT_MS))
        rp_av_reorder_skip(av, now_ms);
}

static void rp_av_reorder_push(rp_av *av, const uint8_t *pkt, size_t n, uint16_t packet_index, int unit, uint64_t now_ms)
{
    if (!av->reorder_started) {
        av->reorder_started = 1;
        av->expected = (uint16_t)(packet_index - unit);
    }
    int d = rp_av_seq_diff(packet_index, av->expected);
    if (d < 0)
        return;
    if (d >= RP_AV_REORDER_SLOTS) {
        while (av->buffered && rp_av_seq_diff(packet_index, av->expected) >= RP_AV_REORDER_SLOTS)
            rp_av_reorder_step(av);
        if (rp_av_seq_diff(packet_index, av->expected) >= RP_AV_REORDER_SLOTS)
            av->expected = packet_index;
        d = rp_av_seq_diff(packet_index, av->expected);
    }
    if (d == 0) {
        rp_av_video_process(av, pkt, n);
        av->expected++;
        rp_av_reorder_drain(av);
        return;
    }
    rp_av_slot *slot = &av->slots[packet_index % RP_AV_REORDER_SLOTS];
    if (slot->len)
        return;
    memcpy(slot->data, pkt, n);
    slot->len = n;
    if (av->buffered++ == 0)
        av->gap_since = now_ms;
    if (av->buffered >= RP_AV_REORDER_LIMIT)
        rp_av_reorder_skip(av, now_ms);
}

static void rp_av_audio_count(rp_av *av, uint16_t packet_index)
{
    if (!rp_av_window_accept(&av->audio_packets, packet_index))
        return;
    av->audio_received = rp_av_sat_add(av->audio_received, 1);
    if (!av->audio_have_range) {
        av->audio_have_range = 1;
        av->audio_first = packet_index;
        av->audio_min = 0;
        av->audio_max = 0;
        return;
    }
    int off = rp_av_seq_diff(packet_index, av->audio_first);
    if (off < av->audio_min)
        av->audio_min = off;
    if (off > av->audio_max)
        av->audio_max = off;
}

static void rp_av_audio_deliver(rp_av *av, int haptics, uint16_t frame, const uint8_t *data, size_t n)
{
    int fresh = haptics ? rp_av_window_accept_newer(&av->haptic, frame) : rp_av_window_accept(&av->sound, frame);
    if (fresh && av->cb.audio)
        av->cb.audio(av->cb.user, data, n, haptics);
}

static int rp_av_audio(rp_av *av, const rp_av_header *h)
{
    uint32_t d = h->dword2;
    size_t unit_size = (d >> 8) & 0xff;
    int fec = (int)((d >> 4) & 0xf);
    int source = (int)(d & 0xf);
    size_t units = (size_t)(source + fec);
    if (!unit_size || !units || h->payload_len != units * unit_size)
        return -1;
    rp_av_audio_count(av, h->packet_index);
    if (!h->haptics && h->codec != RP_AV_CODEC_OPUS)
        return 0;
    int frame_index = h->frame_index;
    for (int j = 0; j < fec; j++) {
        if (frame_index < 0x8000 && frame_index + j < fec + 1)
            continue;
        uint16_t frame = (uint16_t)(frame_index - fec + j);
        rp_av_audio_deliver(av, h->haptics, frame, h->payload + (size_t)(source + j) * unit_size, unit_size);
    }
    for (int i = 0; i < source; i++)
        rp_av_audio_deliver(av, h->haptics, (uint16_t)(frame_index + i), h->payload + (size_t)i * unit_size, unit_size);
    return 0;
}

rp_av *rp_av_new(const rp_av_cb *cb, int hevc)
{
    rp_av *av = calloc(1, sizeof(*av));
    if (!av)
        return NULL;
    av->store = malloc(RP_AV_MAX_FRAME);
    av->out = malloc(RP_AV_MAX_FRAME);
    if (!av->store || !av->out) {
        rp_av_free(av);
        return NULL;
    }
    if (cb)
        av->cb = *cb;
    av->hevc = hevc != 0;
    return av;
}

void rp_av_free(rp_av *av)
{
    if (!av)
        return;
    free(av->store);
    free(av->out);
    free(av);
}

int rp_av_packet(rp_av *av, const uint8_t *pkt, size_t n, uint64_t now_ms)
{
    rp_av_header h;
    if (!av || rp_av_parse(pkt, n, &h) != 0)
        return -1;
    if (h.kind == RP_AV_KIND_AUDIO)
        return rp_av_audio(av, &h);
    rp_av_video_shape s;
    if (n > RP_AV_MAX_DATAGRAM || rp_av_video_shape_of(&h, &s) != 0)
        return -1;
    rp_av_reorder_push(av, pkt, n, h.packet_index, s.unit, now_ms);
    rp_av_reorder_timeout(av, now_ms);
    return 0;
}

void rp_av_tick(rp_av *av, uint64_t now_ms)
{
    if (av)
        rp_av_reorder_timeout(av, now_ms);
}

void rp_av_counts(rp_av *av, uint16_t *received, uint16_t *lost)
{
    uint32_t rec = 0, lst = 0;
    if (av) {
        uint32_t audio_lost = 0;
        if (av->audio_have_range) {
            long span = (long)av->audio_max - (long)av->audio_min + 1;
            if (span > (long)av->audio_received)
                audio_lost = (uint32_t)(span - (long)av->audio_received);
        }
        rec = rp_av_sat_add(av->video_received, av->audio_received);
        lst = rp_av_sat_add(av->video_lost, audio_lost);
        uint32_t cap = rp_av_sat_add(rec, lst) / RP_AV_LOST_CAP_DIVISOR;
        if (lst > cap)
            lst = cap;
        av->video_received = 0;
        av->video_lost = 0;
        av->audio_received = 0;
        av->audio_have_range = 0;
        memset(&av->audio_packets, 0, sizeof(av->audio_packets));
    }
    if (received)
        *received = rec > 0xffff ? 0xffff : (uint16_t)rec;
    if (lost)
        *lost = lst > 0xffff ? 0xffff : (uint16_t)lst;
}
