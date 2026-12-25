#include "rp_net.h"
#include "rp.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#ifdef _WIN32
#include <bcrypt.h>

int rp_random(void *buf, size_t n)
{
    return BCryptGenRandom(NULL, buf, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0 ? 0 : -1;
}
#else
int rp_random(void *buf, size_t n)
{
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    size_t got = 0;
    while (got < n) {
        ssize_t r = read(fd, (char *)buf + got, n - got);
        if (r <= 0) {
            close(fd);
            return -1;
        }
        got += (size_t)r;
    }
    close(fd);
    return 0;
}
#endif

void rp_sleep_ms(int ms)
{
    struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000L};
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

static int addr_of(const char *host, int port, struct sockaddr_in *sa)
{
    memset(sa, 0, sizeof(*sa));
    sa->sin_family = AF_INET;
    sa->sin_port = htons((uint16_t)port);
    return inet_pton(AF_INET, host, &sa->sin_addr) == 1 ? 0 : -1;
}

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int wait_fd(int fd, short ev, long long deadline)
{
    for (;;) {
        long long left = deadline - now_ms();
        if (left <= 0)
            return RP_E_TIMEOUT;
        struct pollfd p = {fd, ev, 0};
        int r = poll(&p, 1, (int)left);
        if (r > 0)
            return 0;
        if (r == 0)
            return RP_E_TIMEOUT;
        if (errno != EINTR)
            return RP_E_NET;
    }
}

int rp_udp_send(const char *host, int port, const void *data, size_t n)
{
    struct sockaddr_in sa;
    if (addr_of(host, port, &sa) != 0)
        return RP_E_BAD;
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return RP_E_NET;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
    ssize_t s = sendto(fd, data, n, 0, (struct sockaddr *)&sa, sizeof(sa));
    close(fd);
    return s == (ssize_t)n ? RP_OK : RP_E_NET;
}

int rp_udp_exchange(const char *host, int port, int local_port, const void *data, size_t n, void *out, size_t cap, int timeout_ms)
{
    struct sockaddr_in sa;
    if (addr_of(host, port, &sa) != 0)
        return RP_E_BAD;
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return RP_E_NET;
    if (local_port > 0) {
        struct sockaddr_in me;
        memset(&me, 0, sizeof(me));
        me.sin_family = AF_INET;
        me.sin_port = htons((uint16_t)local_port);
        int one = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        bind(fd, (struct sockaddr *)&me, sizeof(me));
    }
    long long deadline = now_ms() + timeout_ms;
    long long resend = 0;
    int rc = RP_E_TIMEOUT;
    while (now_ms() < deadline) {
        if (now_ms() >= resend) {
            if (sendto(fd, data, n, 0, (struct sockaddr *)&sa, sizeof(sa)) != (ssize_t)n) {
                rc = RP_E_NET;
                break;
            }
            resend = now_ms() + 500;
        }
        long long until = resend < deadline ? resend : deadline;
        if (wait_fd(fd, POLLIN, until) != 0)
            continue;
        struct sockaddr_in from;
        socklen_t fl = sizeof(from);
        ssize_t r = recvfrom(fd, out, cap, 0, (struct sockaddr *)&from, &fl);
        if (r > 0 && from.sin_addr.s_addr == sa.sin_addr.s_addr) {
            rc = (int)r;
            break;
        }
    }
    close(fd);
    return rc;
}

int rp_tcp_exchange(const char *host, int port, const void *data, size_t n, void *out, size_t cap, int timeout_ms)
{
    struct sockaddr_in sa;
    if (addr_of(host, port, &sa) != 0)
        return RP_E_BAD;
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return RP_E_NET;
    long long deadline = now_ms() + timeout_ms;
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    int rc = RP_E_NET;
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0 && errno != EINPROGRESS)
        goto out;
    if ((rc = wait_fd(fd, POLLOUT, deadline)) != 0)
        goto out;
    int err = 0;
    socklen_t el = sizeof(err);
    getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el);
    if (err) {
        rc = err == ECONNREFUSED ? RP_E_REFUSED : RP_E_NET;
        goto out;
    }
    size_t sent = 0;
    while (sent < n) {
        if ((rc = wait_fd(fd, POLLOUT, deadline)) != 0)
            goto out;
        ssize_t s = send(fd, (const char *)data + sent, n - sent, MSG_NOSIGNAL);
        if (s < 0 && errno != EAGAIN && errno != EINTR) {
            rc = RP_E_NET;
            goto out;
        }
        if (s > 0)
            sent += (size_t)s;
    }
    size_t got = 0;
    while (got < cap) {
        int w = wait_fd(fd, POLLIN, deadline);
        if (w != 0) {
            rc = got ? (int)got : w;
            goto out;
        }
        ssize_t r = recv(fd, (char *)out + got, cap - got, 0);
        if (r == 0)
            break;
        if (r < 0) {
            if (errno == EAGAIN || errno == EINTR)
                continue;
            rc = got ? (int)got : RP_E_NET;
            goto out;
        }
        got += (size_t)r;
    }
    rc = (int)got;
out:
    close(fd);
    return rc;
}
