#ifndef PS5T_SSHD_H
#define PS5T_SSHD_H

#include "toolbox.h"

tb_server *sshd_server(void);
int sshd_prepare(char *err_key, size_t cap);
void sshd_fingerprint(char *out, size_t cap);
void sshd_release(void);

#endif
