#ifndef PS5T_FUZZ_SSHFAKE_H
#define PS5T_FUZZ_SSHFAKE_H

#define wolfSSH_stream_send fz_ssh_send
#define wolfSSH_stream_read fz_ssh_read
#define wolfSSH_worker fz_ssh_worker
#define wolfSSH_get_error fz_ssh_get_error
#define wolfSSH_stream_exit fz_ssh_exit

#include "../../src/toolbox/sshd.c"
#include "fsbox.h"

static const uint8_t *ssh_in;
static size_t ssh_left;
static int ssh_err;
static sbuf ssh_out;
static tb_server ssh_fake_srv = {.name = "fuzz", .lock = PTHREAD_MUTEX_INITIALIZER, .listen_fd = -1};

int fz_ssh_send(WOLFSSH *ssh, byte *buf, word32 sz)
{
    (void)ssh;
    if (ssh_out.len < (1u << 20))
        sb_putn(&ssh_out, (const char *)buf, sz);
    return (int)sz;
}

int fz_ssh_read(WOLFSSH *ssh, byte *buf, word32 sz)
{
    (void)ssh;
    if (!ssh_left) {
        ssh_err = WS_EOF;
        return WS_FATAL_ERROR;
    }
    size_t n = sz < ssh_left ? sz : ssh_left;
    if (n > 97)
        n = 97 + (ssh_left % 300);
    if (n > sz)
        n = sz;
    if (n > ssh_left)
        n = ssh_left;
    memcpy(buf, ssh_in, n);
    ssh_in += n;
    ssh_left -= n;
    return (int)n;
}

int fz_ssh_worker(WOLFSSH *ssh, word32 *id)
{
    (void)ssh;
    (void)id;
    return WS_SUCCESS;
}

int fz_ssh_get_error(const WOLFSSH *ssh)
{
    (void)ssh;
    return ssh_err;
}

int fz_ssh_exit(WOLFSSH *ssh, int status)
{
    (void)ssh;
    (void)status;
    return WS_SUCCESS;
}

static ssh_sess *ssh_new(tb_client *cl, const uint8_t *d, size_t n)
{
    memset(cl, 0, sizeof(*cl));
    cl->srv = &ssh_fake_srv;
    cl->fd = -1;
    cl->aux_fd = -1;
    ssh_sess *s = calloc(1, sizeof(*s));
    s->c = cl;
    s->ssh = (WOLFSSH *)cl;
    s->idle_until = INT64_MAX / 2;
    str_copy(s->cwd, sizeof(s->cwd), "/");
    for (int i = 0; i < SFTP_HANDLES; i++)
        s->h[i].fd = -1;
    ssh_in = d;
    ssh_left = n;
    ssh_err = 0;
    sb_reset(&ssh_out);
    return s;
}

#endif
