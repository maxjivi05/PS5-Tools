#include "rp.h"
#include "rp_net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DDP_VERSION "00030010"

size_t rp_ddp_search_packet(char *out, size_t cap)
{
    int n = snprintf(out, cap, "SRCH * HTTP/1.1\ndevice-discovery-protocol-version:" DDP_VERSION "\n");
    if (n <= 0 || (size_t)n + 1 > cap)
        return 0;
    out[n] = 0;
    return (size_t)n + 1;
}

uint64_t rp_wake_credential(const uint8_t regist_key[16])
{
    char text[17];
    size_t n = 0;
    while (n < 16 && regist_key[n])
        text[n] = (char)regist_key[n], n++;
    text[n] = 0;
    return n ? strtoull(text, NULL, 16) : 0;
}

size_t rp_ddp_wake_packet(uint64_t credential, char *out, size_t cap)
{
    int n = snprintf(out, cap,
                     "WAKEUP * HTTP/1.1\nclient-type:vr\nauth-type:R\nmodel:w\napp-type:r\nuser-credential:%llu\n"
                     "device-discovery-protocol-version:" DDP_VERSION "\n",
                     (unsigned long long)credential);
    if (n <= 0 || (size_t)n + 1 > cap)
        return 0;
    out[n] = 0;
    return (size_t)n + 1;
}

static void field(const char *line, size_t n, const char *key, char *out, size_t cap)
{
    size_t k = strlen(key);
    if (n <= k || strncmp(line, key, k) != 0 || line[k] != ':')
        return;
    size_t len = n - k - 1;
    if (len >= cap)
        len = cap - 1;
    memcpy(out, line + k + 1, len);
    out[len] = 0;
}

int rp_ddp_parse(const char *buf, size_t n, rp_ddp_info *out)
{
    memset(out, 0, sizeof(*out));
    while (n && buf[n - 1] == 0)
        n--;
    if (n < 12 || strncmp(buf, "HTTP/1.1 ", 9) != 0)
        return RP_E_BAD;
    out->status = atoi(buf + 9);
    const char *p = memchr(buf, '\n', n);
    while (p && (size_t)(p - buf) < n) {
        p++;
        const char *e = memchr(p, '\n', n - (size_t)(p - buf));
        size_t len = e ? (size_t)(e - p) : n - (size_t)(p - buf);
        if (len && p[len - 1] == '\r')
            len--;
        field(p, len, "host-id", out->host_id, sizeof(out->host_id));
        field(p, len, "host-name", out->host_name, sizeof(out->host_name));
        field(p, len, "host-type", out->host_type, sizeof(out->host_type));
        field(p, len, "system-version", out->system_version, sizeof(out->system_version));
        field(p, len, "running-app-name", out->app_name, sizeof(out->app_name));
        field(p, len, "running-app-titleid", out->title_id, sizeof(out->title_id));
        p = e;
    }
    return out->status == 200 || out->status == 620 ? RP_OK : RP_E_BAD;
}

int rp_ddp_probe(const char *host, rp_ddp_info *out, int timeout_ms)
{
    char pkt[128], buf[2048];
    size_t n = rp_ddp_search_packet(pkt, sizeof(pkt));
    int got = rp_udp_exchange(host, RP_DDP_PORT, 0, pkt, n, buf, sizeof(buf) - 1, timeout_ms);
    if (got < 0)
        return got;
    return rp_ddp_parse(buf, (size_t)got, out);
}

int rp_wake(const char *host, const uint8_t regist_key[16])
{
    uint64_t cred = rp_wake_credential(regist_key);
    if (!cred)
        return RP_E_BAD;
    char pkt[256];
    size_t n = rp_ddp_wake_packet(cred, pkt, sizeof(pkt));
    int rc = RP_E_BAD;
    for (int i = 0; i < 3 && n; i++)
        rc = rp_udp_send(host, RP_DDP_PORT, pkt, n);
    return rc;
}
