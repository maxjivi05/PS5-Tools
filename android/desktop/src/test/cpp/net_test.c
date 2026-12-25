#include "rp.h"
#include "rp_net.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define HOST "127.0.0.1"

static int g_failed;

static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok" : "FAILED", what);
    g_failed |= !ok;
}

static int listener(int type, int *port)
{
    struct sockaddr_in sa;
    socklen_t n = sizeof(sa);
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int fd = socket(AF_INET, type, 0);
    if (fd < 0 || bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0 || getsockname(fd, (struct sockaddr *)&sa, &n) != 0)
        return -1;
    *port = ntohs(sa.sin_port);
    return fd;
}

static void *tcp_echo(void *arg)
{
    char buf[64];
    int fd = (int)accept(*(int *)arg, NULL, NULL);
    ssize_t n = recv(fd, buf, sizeof(buf), 0);
    if (n > 0)
        send(fd, buf, (size_t)n, 0);
    close(fd);
    return NULL;
}

static void *udp_echo(void *arg)
{
    char buf[64];
    struct sockaddr_in from;
    socklen_t fl = sizeof(from);
    ssize_t n = recvfrom(*(int *)arg, buf, sizeof(buf), 0, (struct sockaddr *)&from, &fl);
    if (n > 0)
        sendto(*(int *)arg, buf, (size_t)n, 0, (struct sockaddr *)&from, fl);
    return NULL;
}

int main(void)
{
    unsigned char a[16] = {0}, b[16] = {0};
    char out[64];
    int port = 0;
    pthread_t thread;
    check(rp_udp_send(HOST, 9, "x", 1) == RP_OK, "udp send");
    check(rp_random(a, sizeof(a)) == 0 && rp_random(b, sizeof(b)) == 0 && memcmp(a, b, sizeof(a)) != 0, "random");

    int fd = listener(SOCK_DGRAM, &port);
    check(fd >= 0 && pthread_create(&thread, NULL, udp_echo, &fd) == 0, "udp listener");
    check(rp_udp_exchange(HOST, port, 0, "hello", 5, out, sizeof(out), 3000) == 5 && memcmp(out, "hello", 5) == 0, "udp exchange");
    pthread_join(thread, NULL);
    check(rp_udp_exchange(HOST, port, 0, "hello", 5, out, sizeof(out), 700) == RP_E_TIMEOUT, "udp timeout");
    close(fd);

    fd = listener(SOCK_STREAM, &port);
    check(fd >= 0 && listen(fd, 1) == 0 && pthread_create(&thread, NULL, tcp_echo, &fd) == 0, "tcp listener");
    check(rp_tcp_exchange(HOST, port, "hello", 5, out, sizeof(out), 3000) == 5 && memcmp(out, "hello", 5) == 0, "tcp exchange");
    pthread_join(thread, NULL);
    close(fd);
    check(rp_tcp_exchange(HOST, port, "hello", 5, out, sizeof(out), 5000) == RP_E_REFUSED, "tcp refused");
    return g_failed;
}
