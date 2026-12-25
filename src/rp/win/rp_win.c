#define PS5T_RP_WIN_IMPL
#include "rp_win.h"

#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <sys/time.h>

static pthread_once_t g_once = PTHREAD_ONCE_INIT;

static void start(void)
{
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);
}

static int code_of(int wsa)
{
    switch (wsa) {
    case 0:
        return 0;
    case WSAEWOULDBLOCK:
        return EAGAIN;
    case WSAEINTR:
        return EINTR;
    case WSAECONNREFUSED:
        return ECONNREFUSED;
    case WSAECONNRESET:
        return ECONNRESET;
    case WSAETIMEDOUT:
        return ETIMEDOUT;
    case WSAEINVAL:
        return EINVAL;
    default:
        return EIO;
    }
}

static int done(int rc)
{
    if (rc == SOCKET_ERROR)
        errno = code_of(WSAGetLastError());
    return rc;
}

static int length(size_t n)
{
    return n > INT_MAX ? INT_MAX : (int)n;
}

int rpw_socket(int family, int type, int protocol)
{
    pthread_once(&g_once, start);
    SOCKET s = socket(family, type, protocol);
    return s == INVALID_SOCKET ? done(SOCKET_ERROR) : (int)s;
}

int rpw_close(int fd)
{
    return done(closesocket((SOCKET)fd));
}

int rpw_connect(int fd, const struct sockaddr *sa, socklen_t n)
{
    int rc = done(connect((SOCKET)fd, sa, n));
    if (rc != 0 && errno == EAGAIN)
        errno = EINPROGRESS;
    return rc;
}

int rpw_bind(int fd, const struct sockaddr *sa, socklen_t n)
{
    return done(bind((SOCKET)fd, sa, n));
}

int rpw_setsockopt(int fd, int level, int name, const void *value, socklen_t n)
{
    if (level == SOL_SOCKET && (name == SO_SNDTIMEO || name == SO_RCVTIMEO) && n == (socklen_t)sizeof(struct timeval)) {
        const struct timeval *tv = value;
        DWORD ms = (DWORD)(tv->tv_sec * 1000 + tv->tv_usec / 1000);
        return done(setsockopt((SOCKET)fd, level, name, (const char *)&ms, sizeof(ms)));
    }
    return done(setsockopt((SOCKET)fd, level, name, value, n));
}

int rpw_getsockopt(int fd, int level, int name, void *value, socklen_t *n)
{
    int rc = done(getsockopt((SOCKET)fd, level, name, value, n));
    if (rc == 0 && level == SOL_SOCKET && name == SO_ERROR)
        *(int *)value = code_of(*(int *)value);
    return rc;
}

int rpw_fcntl(int fd, int command, ...)
{
    if (command != F_SETFL)
        return 0;
    va_list args;
    va_start(args, command);
    u_long on = (va_arg(args, int) & O_NONBLOCK) != 0;
    va_end(args);
    return done(ioctlsocket((SOCKET)fd, FIONBIO, &on));
}

int rpw_poll(struct pollfd *p, unsigned count, int timeout_ms)
{
    if (count != 1) {
        errno = EINVAL;
        return -1;
    }
    fd_set in, out, bad;
    FD_ZERO(&in);
    FD_ZERO(&out);
    FD_ZERO(&bad);
    if (p->events & POLLIN)
        FD_SET(p->fd, &in);
    if (p->events & POLLOUT)
        FD_SET(p->fd, &out);
    FD_SET(p->fd, &bad);
    if (timeout_ms < 0)
        timeout_ms = 0;
    struct timeval tv = {timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    int rc = done(select(0, &in, &out, &bad, &tv));
    p->revents = 0;
    if (rc > 0)
        p->revents = (short)((FD_ISSET(p->fd, &in) ? POLLIN : 0) | (FD_ISSET(p->fd, &out) ? POLLOUT : 0) | (FD_ISSET(p->fd, &bad) ? POLLERR : 0));
    return rc > 0 ? 1 : rc;
}

ssize_t rpw_send(int fd, const void *data, size_t n, int flags)
{
    return done(send((SOCKET)fd, data, length(n), flags));
}

ssize_t rpw_recv(int fd, void *out, size_t cap, int flags)
{
    int rc = recv((SOCKET)fd, out, length(cap), flags);
    return rc == SOCKET_ERROR && WSAGetLastError() == WSAEMSGSIZE ? length(cap) : done(rc);
}

ssize_t rpw_sendto(int fd, const void *data, size_t n, int flags, const struct sockaddr *sa, socklen_t sn)
{
    return done(sendto((SOCKET)fd, data, length(n), flags, sa, sn));
}

ssize_t rpw_recvfrom(int fd, void *out, size_t cap, int flags, struct sockaddr *sa, socklen_t *sn)
{
    int rc = recvfrom((SOCKET)fd, out, length(cap), flags, sa, sn);
    return rc == SOCKET_ERROR && WSAGetLastError() == WSAEMSGSIZE ? length(cap) : done(rc);
}
