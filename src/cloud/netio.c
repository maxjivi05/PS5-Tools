#include "netio.h"
#include "../core/util.h"
#include "../net/dnsfb.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

static int resolve(const char *host, char *ip, size_t cap)
{
    if (dns_is_ip(host)) {
        str_copy(ip, cap, host);
        return 0;
    }
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, NULL, &hints, &res) == 0 && res) {
        struct sockaddr_in *sa = (struct sockaddr_in *)res->ai_addr;
        inet_ntop(AF_INET, &sa->sin_addr, ip, (socklen_t)cap);
        freeaddrinfo(res);
        return 0;
    }
    return dns_public_a(host, ip, cap);
}

int netio_timeouts(int fd, int ms)
{
    struct timeval tv = {ms / 1000, (ms % 1000) * 1000};
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) != 0)
        return -1;
    return setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

int netio_connect(const char *host, int port, int timeout_ms, char *err, size_t cap)
{
    char ip[64];
    if (!host || !host[0] || port <= 0 || port > 65535 || resolve(host, ip, sizeof(ip)) != 0) {
        str_copy(err, cap, "error.server_unreachable");
        return -1;
    }
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((unsigned short)port);
    if (inet_pton(AF_INET, ip, &sa.sin_addr) != 1) {
        str_copy(err, cap, "error.server_unreachable");
        return -1;
    }
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        str_copy(err, cap, "error.network");
        return -1;
    }
    int fl = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    int rc = connect(fd, (struct sockaddr *)&sa, sizeof(sa));
    if (rc != 0 && errno == EINPROGRESS) {
        struct pollfd p = {fd, POLLOUT, 0};
        rc = poll(&p, 1, timeout_ms) == 1 ? 0 : -1;
        if (rc == 0) {
            int so = 0;
            socklen_t sl = sizeof(so);
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so, &sl) != 0 || so != 0)
                rc = -1;
        }
    }
    if (rc != 0) {
        close(fd);
        str_copy(err, cap, "error.server_unreachable");
        return -1;
    }
    fcntl(fd, F_SETFL, fl);
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    netio_timeouts(fd, NETIO_IO_MS);
    return fd;
}

int netio_send_all(int fd, const void *buf, size_t n, char *err, size_t cap)
{
    const char *p = buf;
    while (n) {
        ssize_t k = send(fd, p, n, MSG_NOSIGNAL);
        if (k < 0 && errno == EINTR)
            continue;
        if (k <= 0) {
            str_copy(err, cap, (errno == EAGAIN || errno == EWOULDBLOCK) ? "error.timeout" : "error.network");
            return -1;
        }
        p += k;
        n -= (size_t)k;
    }
    return 0;
}

ssize_t netio_recv(int fd, void *buf, size_t cap, char *err, size_t ecap)
{
    for (;;) {
        ssize_t k = recv(fd, buf, cap, 0);
        if (k < 0 && errno == EINTR)
            continue;
        if (k < 0)
            str_copy(err, ecap, (errno == EAGAIN || errno == EWOULDBLOCK) ? "error.timeout" : "error.network");
        return k;
    }
}

int netio_peer_ip(int fd, char *out, size_t cap)
{
    struct sockaddr_in sa;
    socklen_t sl = sizeof(sa);
    if (getpeername(fd, (struct sockaddr *)&sa, &sl) != 0)
        return -1;
    return inet_ntop(AF_INET, &sa.sin_addr, out, (socklen_t)cap) ? 0 : -1;
}

void netio_close(int fd)
{
    if (fd >= 0)
        close(fd);
}
