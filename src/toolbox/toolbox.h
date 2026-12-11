#ifndef PS5T_TOOLBOX_H
#define PS5T_TOOLBOX_H

#include "../core/util.h"

#include <pthread.h>
#include <sys/stat.h>

#define TB_MAX_CLIENTS 8
#define TB_IDLE_SEC 600

int toolbox_start(void);
void toolbox_reload(void);
void toolbox_retry(void);
void toolbox_stop(void);
void toolbox_status_json(sbuf *out);

typedef struct tb_server tb_server;
typedef struct tb_client tb_client;
typedef void (*tb_client_fn)(tb_client *c);

struct tb_client {
    tb_server *srv;
    int fd;
    int aux_fd;
    int used;
    unsigned gen;
};

struct tb_server {
    const char *name;
    const char *busy;
    int max_clients;
    tb_client_fn fn;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    int listen_fd;
    int wake[2];
    int port;
    int running;
    int stop;
    int nclients;
    int cond_ready;
    pthread_t thread;
    tb_client clients[TB_MAX_CLIENTS];
};

int tb_server_start(tb_server *s, int port);
void tb_server_stop(tb_server *s, int wait_clients);
int tb_server_clients(tb_server *s);
int tb_server_stopping(tb_client *c);
void tb_client_set_aux(tb_client *c, int fd);

int tb_send_all(int fd, const void *buf, size_t len);
void tb_sock_timeout(int fd, int sec);
void tb_ls_line(sbuf *out, const char *name, const struct stat *st, int64_t now);
void tb_human_size(char *out, size_t cap, uint64_t v);

#endif
