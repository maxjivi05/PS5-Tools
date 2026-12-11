#ifndef PS5T_RP_CRYPT_H
#define PS5T_RP_CRYPT_H

#include <mbedtls/aes.h>
#include <stddef.h>
#include <stdint.h>

#define RP_GK_LOCAL 2
#define RP_GK_REMOTE 3

typedef struct {
    mbedtls_aes_context aes;
    uint8_t key[16];
    uint8_t iv[16];
    uint8_t gmac_base[16];
    uint8_t gmac_key[16];
    uint64_t gmac_index;
} rp_gk;

typedef struct {
    uint8_t priv[32];
    uint8_t pub[65];
} rp_ecdh;

int rp_ecdh_generate(rp_ecdh *e);
int rp_ecdh_from_private(rp_ecdh *e, const uint8_t priv[32]);
void rp_ecdh_sign(const uint8_t handshake_key[16], const uint8_t pub[65], uint8_t sig[32]);
int rp_ecdh_derive(const rp_ecdh *e, const uint8_t remote_pub[65], const uint8_t remote_sig[32], const uint8_t handshake_key[16],
                   uint8_t secret[32]);

void rp_gk_init(rp_gk *g, int index, const uint8_t handshake_key[16], const uint8_t secret[32]);
void rp_gk_init_raw(rp_gk *g, const uint8_t key[16], const uint8_t iv[16], const uint8_t gmac_base[16]);
void rp_gk_free(rp_gk *g);
void rp_gk_stream(rp_gk *g, uint64_t pos, uint8_t *out, size_t n);
void rp_gk_apply(rp_gk *g, uint64_t pos, uint8_t *buf, size_t n);
void rp_gk_gmac(rp_gk *g, uint64_t key_pos, const uint8_t *buf, size_t n, uint8_t tag[4]);
void rp_gk_gmac_key(uint64_t index, const uint8_t base[16], const uint8_t iv[16], uint8_t out[16]);

void rp_ctrl_ambassador(const uint8_t nonce[16], uint8_t out[16]);
void rp_ctrl_bright(const uint8_t rp_key[16], const uint8_t nonce[16], uint8_t out[16]);
void rp_ctrl_crypt(const uint8_t bright[16], const uint8_t ambassador[16], uint64_t counter, int encrypt, const uint8_t *in, uint8_t *out,
                   size_t n);

#endif
