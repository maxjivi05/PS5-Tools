#ifndef PS5T_AUTH_H
#define PS5T_AUTH_H

#include <stddef.h>
#include <stdint.h>

#define AUTH_TOKEN_LEN 64
#define AUTH_PEER_LEN 48

void auth_random(void *buf, size_t n);
void hmac_sha256(const void *key, size_t klen, const void *msg, size_t mlen, uint8_t out[32]);
void pbkdf2_sha256(const char *pass, const uint8_t *salt, size_t slen, unsigned iter, uint8_t *out, size_t olen);

int auth_load(void);
int auth_configured(void);
void auth_username(char *out, size_t cap);
int auth_set(const char *user, const char *pass, char *err, size_t cap);
int auth_clear(void);
int auth_check_peer(const char *user, const char *pass, const char *peer);
void auth_peer_name(int fd, char *out, size_t cap);

int auth_session_create(char out[AUTH_TOKEN_LEN + 1]);
int auth_session_valid(const char *token);
void auth_session_revoke(const char *token);

#endif
