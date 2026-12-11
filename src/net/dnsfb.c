#include "dnsfb.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

int dns_is_ip(const char *host)
{
    struct in_addr a;
    return host && (inet_pton(AF_INET, host, &a) == 1 || strchr(host, ':') != NULL);
}

size_t dns_build_query(const char *host, uint16_t id, unsigned char *out, size_t cap)
{
    size_t hl = host ? strlen(host) : 0;
    if (hl == 0 || hl > 253 || cap < 12 + hl + 2 + 4)
        return 0;
    memset(out, 0, 12);
    out[0] = (unsigned char)(id >> 8);
    out[1] = (unsigned char)id;
    out[2] = 0x01;
    out[5] = 1;
    size_t n = 12;
    const char *p = host;
    while (*p) {
        const char *dot = strchr(p, '.');
        size_t len = dot ? (size_t)(dot - p) : strlen(p);
        if (len == 0 || len > 63)
            return 0;
        out[n++] = (unsigned char)len;
        memcpy(out + n, p, len);
        n += len;
        p += len;
        if (*p == '.')
            p++;
    }
    out[n++] = 0;
    out[n++] = 0;
    out[n++] = 1;
    out[n++] = 0;
    out[n++] = 1;
    return n;
}

static int skip_name(const unsigned char *msg, size_t len, size_t *pos)
{
    size_t p = *pos;
    for (int guard = 0; guard < 128; guard++) {
        if (p >= len)
            return -1;
        unsigned char l = msg[p];
        if ((l & 0xc0) == 0xc0) {
            if (p + 1 >= len)
                return -1;
            *pos = p + 2;
            return 0;
        }
        if (l & 0xc0)
            return -1;
        if (l == 0) {
            *pos = p + 1;
            return 0;
        }
        p += 1 + (size_t)l;
    }
    return -1;
}

int dns_parse_a(const unsigned char *msg, size_t len, uint16_t id, char *ip, size_t cap)
{
    if (len < 12 || ((msg[0] << 8) | msg[1]) != id || !(msg[2] & 0x80) || (msg[3] & 0x0f) != 0)
        return -1;
    unsigned qd = (unsigned)((msg[4] << 8) | msg[5]);
    unsigned an = (unsigned)((msg[6] << 8) | msg[7]);
    size_t pos = 12;
    for (unsigned i = 0; i < qd; i++) {
        if (skip_name(msg, len, &pos) != 0 || pos + 4 > len)
            return -1;
        pos += 4;
    }
    for (unsigned i = 0; i < an; i++) {
        if (skip_name(msg, len, &pos) != 0 || pos + 10 > len)
            return -1;
        unsigned type = (unsigned)((msg[pos] << 8) | msg[pos + 1]);
        unsigned klass = (unsigned)((msg[pos + 2] << 8) | msg[pos + 3]);
        size_t rdlen = (size_t)((msg[pos + 8] << 8) | msg[pos + 9]);
        pos += 10;
        if (pos + rdlen > len)
            return -1;
        if (type == 1 && klass == 1 && rdlen == 4) {
            const unsigned char *a = msg + pos;
            if (a[0] == 0 || a[0] == 127)
                return -1;
            snprintf(ip, cap, "%u.%u.%u.%u", a[0], a[1], a[2], a[3]);
            return 0;
        }
        pos += rdlen;
    }
    return -1;
}

static int ask(const char *server, const char *host, char *ip, size_t cap)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return -1;
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(53);
    inet_pton(AF_INET, server, &sa.sin_addr);
    uint16_t id = (uint16_t)((unsigned)time(NULL) ^ (unsigned)(uintptr_t)&sa);
    unsigned char q[300], r[1500];
    size_t qn = dns_build_query(host, id, q, sizeof(q));
    int rc = -1;
    if (qn && sendto(fd, q, qn, 0, (struct sockaddr *)&sa, sizeof(sa)) == (ssize_t)qn) {
        struct pollfd pf = {fd, POLLIN, 0};
        for (int tries = 0; tries < 4 && rc != 0; tries++) {
            if (poll(&pf, 1, 750) <= 0)
                continue;
            ssize_t n = recv(fd, r, sizeof(r), 0);
            if (n > 0)
                rc = dns_parse_a(r, (size_t)n, id, ip, cap);
        }
    }
    close(fd);
    return rc;
}

int dns_public_a(const char *host, char *ip, size_t cap)
{
    static const char *const servers[] = {"1.1.1.1", "8.8.8.8"};
    if (!host || dns_is_ip(host))
        return -1;
    for (size_t i = 0; i < sizeof(servers) / sizeof(servers[0]); i++)
        if (ask(servers[i], host, ip, cap) == 0)
            return 0;
    return -1;
}
