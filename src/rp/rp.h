#ifndef PS5T_RP_H
#define PS5T_RP_H

#include <stddef.h>
#include <stdint.h>

#define RP_DDP_PORT 9302
#define RP_PORT 9295
#define RP_STREAM_PORT 9296

#define RP_OK 0
#define RP_E_NET (-1)
#define RP_E_TIMEOUT (-2)
#define RP_E_REFUSED (-3)
#define RP_E_BAD (-4)

typedef struct {
    uint8_t regist_key[16];
    uint8_t rp_key[16];
    char mac[32];
    char nickname[64];
} rp_creds;

typedef struct {
    int status;
    char host_id[32];
    char host_name[64];
    char host_type[16];
    char system_version[16];
    char app_name[64];
    char title_id[16];
} rp_ddp_info;

void rp_hmac_iv(const uint8_t nonce[16], uint64_t counter, uint8_t iv[16]);
void rp_regist_seed(uint32_t pin, int init_off, uint8_t seed[16]);
size_t rp_regist_request(const char *account_b64, uint32_t pin, const uint8_t nonce[16], uint8_t *out, size_t cap);
int rp_regist_parse(const uint8_t *resp, size_t n, uint32_t pin, const uint8_t nonce[16], rp_creds *out, char reason[16]);
int rp_regist(const char *host, const char *account_b64, uint32_t pin, rp_creds *out, char reason[16], int timeout_ms);

int rp_ddp_parse(const char *buf, size_t n, rp_ddp_info *out);
size_t rp_ddp_search_packet(char *out, size_t cap);
size_t rp_ddp_wake_packet(uint64_t credential, char *out, size_t cap);
uint64_t rp_wake_credential(const uint8_t regist_key[16]);
int rp_ddp_probe(const char *host, rp_ddp_info *out, int timeout_ms);
int rp_wake(const char *host, const uint8_t regist_key[16]);

int rp_probe_json(const char *host, int timeout_ms, char *out, size_t cap);
int rp_pair_json(const char *host, const char *account_b64, uint32_t pin, int timeout_ms, char *out, size_t cap);
int rp_key_from_hex(const char *hexkey, uint8_t key[16]);

#endif
