#ifndef PS5T_NETIO_H
#define PS5T_NETIO_H

#include <stddef.h>
#include <sys/types.h>

#define NETIO_CONNECT_MS 15000
#define NETIO_IO_MS 60000

int netio_connect(const char *host, int port, int timeout_ms, char *err, size_t cap);
int netio_timeouts(int fd, int ms);
int netio_send_all(int fd, const void *buf, size_t n, char *err, size_t cap);
ssize_t netio_recv(int fd, void *buf, size_t cap, char *err, size_t ecap);
int netio_peer_ip(int fd, char *out, size_t cap);
void netio_close(int fd);

#endif
