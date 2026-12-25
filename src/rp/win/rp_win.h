#ifndef PS5T_RP_WIN_H
#define PS5T_RP_WIN_H

#include <winsock2.h>
#include <ws2tcpip.h>

#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <sys/types.h>
#include <unistd.h>

#define SOCK_CLOEXEC 0
#define MSG_NOSIGNAL 0
#define SHUT_RDWR SD_BOTH
#define F_GETFL 3
#define F_SETFL 4
#define O_NONBLOCK 0x800

int rpw_socket(int family, int type, int protocol);
int rpw_close(int fd);
int rpw_connect(int fd, const struct sockaddr *sa, socklen_t n);
int rpw_bind(int fd, const struct sockaddr *sa, socklen_t n);
int rpw_setsockopt(int fd, int level, int name, const void *value, socklen_t n);
int rpw_getsockopt(int fd, int level, int name, void *value, socklen_t *n);
int rpw_fcntl(int fd, int command, ...);
int rpw_poll(struct pollfd *p, unsigned count, int timeout_ms);
ssize_t rpw_send(int fd, const void *data, size_t n, int flags);
ssize_t rpw_recv(int fd, void *out, size_t cap, int flags);
ssize_t rpw_sendto(int fd, const void *data, size_t n, int flags, const struct sockaddr *sa, socklen_t sn);
ssize_t rpw_recvfrom(int fd, void *out, size_t cap, int flags, struct sockaddr *sa, socklen_t *sn);

#ifndef PS5T_RP_WIN_IMPL
#define socket rpw_socket
#define close rpw_close
#define connect rpw_connect
#define bind rpw_bind
#define setsockopt rpw_setsockopt
#define getsockopt rpw_getsockopt
#define fcntl rpw_fcntl
#define poll rpw_poll
#define send rpw_send
#define recv rpw_recv
#define sendto rpw_sendto
#define recvfrom rpw_recvfrom
#endif

#endif
