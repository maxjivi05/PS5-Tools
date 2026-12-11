#include "rp_crypt.h"
#include "rp.h"
#include "rp_keys.h"
#include "rp_net.h"

#include <mbedtls/bignum.h>
#include <mbedtls/ecp.h>
#include <mbedtls/gcm.h>
#include <mbedtls/md.h>
#include <mbedtls/sha256.h>
#include <string.h>

static void hmac(const uint8_t *key, size_t kn, const uint8_t *msg, size_t n, uint8_t out[32])
{
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, kn, msg, n, out);
}

static int rng(void *ctx, unsigned char *buf, size_t n)
{
    (void)ctx;
    return rp_random(buf, n) == 0 ? 0 : -1;
}

static int ecdh_fill_public(rp_ecdh *e)
{
    mbedtls_ecp_group grp;
    mbedtls_ecp_point q;
    mbedtls_mpi d;
    mbedtls_ecp_group_init(&grp);
    mbedtls_ecp_point_init(&q);
    mbedtls_mpi_init(&d);
    size_t olen = 0;
    int rc = mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_SECP256K1);
    if (!rc)
        rc = mbedtls_mpi_read_binary(&d, e->priv, 32);
    if (!rc)
        rc = mbedtls_ecp_mul(&grp, &q, &d, &grp.G, rng, NULL);
    if (!rc)
        rc = mbedtls_ecp_point_write_binary(&grp, &q, MBEDTLS_ECP_PF_UNCOMPRESSED, &olen, e->pub, sizeof(e->pub));
    mbedtls_mpi_free(&d);
    mbedtls_ecp_point_free(&q);
    mbedtls_ecp_group_free(&grp);
    return rc == 0 && olen == 65 ? 0 : -1;
}

int rp_ecdh_from_private(rp_ecdh *e, const uint8_t priv[32])
{
    memcpy(e->priv, priv, 32);
    return ecdh_fill_public(e);
}

int rp_ecdh_generate(rp_ecdh *e)
{
    mbedtls_ecp_group grp;
    mbedtls_mpi d;
    mbedtls_ecp_group_init(&grp);
    mbedtls_mpi_init(&d);
    int rc = mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_SECP256K1);
    if (!rc)
        rc = mbedtls_ecp_gen_privkey(&grp, &d, rng, NULL);
    if (!rc)
        rc = mbedtls_mpi_write_binary(&d, e->priv, 32);
    mbedtls_mpi_free(&d);
    mbedtls_ecp_group_free(&grp);
    return rc == 0 ? ecdh_fill_public(e) : -1;
}

void rp_ecdh_sign(const uint8_t handshake_key[16], const uint8_t pub[65], uint8_t sig[32])
{
    hmac(handshake_key, 16, pub, 65, sig);
}

int rp_ecdh_derive(const rp_ecdh *e, const uint8_t remote_pub[65], const uint8_t remote_sig[32], const uint8_t handshake_key[16],
                   uint8_t secret[32])
{
    uint8_t want[32];
    rp_ecdh_sign(handshake_key, remote_pub, want);
    uint8_t diff = 0;
    for (int i = 0; i < 32; i++)
        diff |= (uint8_t)(want[i] ^ remote_sig[i]);
    if (diff)
        return -1;
    mbedtls_ecp_group grp;
    mbedtls_ecp_point q, r;
    mbedtls_mpi d;
    mbedtls_ecp_group_init(&grp);
    mbedtls_ecp_point_init(&q);
    mbedtls_ecp_point_init(&r);
    mbedtls_mpi_init(&d);
    int rc = mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_SECP256K1);
    if (!rc)
        rc = mbedtls_ecp_point_read_binary(&grp, &q, remote_pub, 65);
    if (!rc)
        rc = mbedtls_ecp_check_pubkey(&grp, &q);
    if (!rc)
        rc = mbedtls_mpi_read_binary(&d, e->priv, 32);
    if (!rc)
        rc = mbedtls_ecp_mul(&grp, &r, &d, &q, rng, NULL);
    if (!rc)
        rc = mbedtls_mpi_write_binary(&r.MBEDTLS_PRIVATE(X), secret, 32);
    mbedtls_mpi_free(&d);
    mbedtls_ecp_point_free(&r);
    mbedtls_ecp_point_free(&q);
    mbedtls_ecp_group_free(&grp);
    return rc == 0 ? 0 : -1;
}

static void iv_add(const uint8_t iv[16], uint64_t n, uint8_t out[16])
{
    unsigned carry = 0;
    for (int i = 0; i < 16; i++) {
        unsigned add = i < 8 ? (unsigned)((n >> (8 * i)) & 0xff) : 0;
        unsigned v = iv[i] + add + carry;
        out[i] = (uint8_t)v;
        carry = v >> 8;
    }
}

static void fold(const uint8_t md[32], uint8_t out[16])
{
    for (int i = 0; i < 16; i++)
        out[i] = (uint8_t)(md[i] ^ md[i + 16]);
}

void rp_gk_init_raw(rp_gk *g, const uint8_t key[16], const uint8_t iv[16], const uint8_t gmac_base[16])
{
    memset(g, 0, sizeof(*g));
    memcpy(g->key, key, 16);
    memcpy(g->iv, iv, 16);
    memcpy(g->gmac_base, gmac_base, 16);
    memcpy(g->gmac_key, gmac_base, 16);
    mbedtls_aes_init(&g->aes);
    mbedtls_aes_setkey_enc(&g->aes, key, 128);
}

void rp_gk_init(rp_gk *g, int index, const uint8_t handshake_key[16], const uint8_t secret[32])
{
    uint8_t msg[21], h[32], md[32], base[16];
    msg[0] = 1;
    msg[1] = (uint8_t)index;
    msg[2] = 0;
    memcpy(msg + 3, handshake_key, 16);
    msg[19] = 1;
    msg[20] = 0;
    hmac(secret, 32, msg, sizeof(msg), h);
    mbedtls_sha256(h, 32, md, 0);
    fold(md, base);
    rp_gk_init_raw(g, h, h + 16, base);
}

void rp_gk_free(rp_gk *g)
{
    mbedtls_aes_free(&g->aes);
    memset(g, 0, sizeof(*g));
}

void rp_gk_stream(rp_gk *g, uint64_t pos, uint8_t *out, size_t n)
{
    uint64_t block = pos / 16;
    size_t skip = (size_t)(pos % 16);
    size_t done = 0;
    while (done < n) {
        uint8_t ctr[16], ks[16];
        iv_add(g->iv, block++, ctr);
        mbedtls_aes_crypt_ecb(&g->aes, MBEDTLS_AES_ENCRYPT, ctr, ks);
        for (size_t i = skip; i < 16 && done < n; i++)
            out[done++] = ks[i];
        skip = 0;
    }
}

void rp_gk_apply(rp_gk *g, uint64_t pos, uint8_t *buf, size_t n)
{
    uint8_t ks[256];
    size_t done = 0;
    while (done < n) {
        size_t chunk = n - done < sizeof(ks) ? n - done : sizeof(ks);
        rp_gk_stream(g, pos + done, ks, chunk);
        for (size_t i = 0; i < chunk; i++)
            buf[done + i] ^= ks[i];
        done += chunk;
    }
}

void rp_gk_gmac_key(uint64_t index, const uint8_t base[16], const uint8_t iv[16], uint8_t out[16])
{
    uint8_t msg[32], md[32];
    memcpy(msg, base, 16);
    iv_add(iv, index * 44910u, msg + 16);
    mbedtls_sha256(msg, 32, md, 0);
    fold(md, out);
}

void rp_gk_gmac(rp_gk *g, uint64_t key_pos, const uint8_t *buf, size_t n, uint8_t tag[4])
{
    uint64_t index = key_pos > 0 ? (key_pos - 1) / 45000u : 0;
    if (index != g->gmac_index) {
        if (index == 0)
            memcpy(g->gmac_key, g->gmac_base, 16);
        else
            rp_gk_gmac_key(index, g->gmac_base, g->iv, g->gmac_key);
        g->gmac_index = index;
    }
    uint8_t iv[16], full[16];
    iv_add(g->iv, key_pos / 16, iv);
    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, g->gmac_key, 128);
    mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT, 0, iv, 16, buf, n, NULL, NULL, sizeof(full), full);
    mbedtls_gcm_free(&gcm);
    memcpy(tag, full, 4);
}

void rp_ctrl_ambassador(const uint8_t nonce[16], uint8_t out[16])
{
    size_t off = (size_t)(nonce[0] >> 3) * 0x70;
    for (int i = 0; i < 16; i++)
        out[i] = (uint8_t)(((nonce[i] - 0x2d - i) & 0xff) ^ rp_nonce_key[off + (size_t)i]);
}

void rp_ctrl_bright(const uint8_t rp_key[16], const uint8_t nonce[16], uint8_t out[16])
{
    size_t off = (size_t)(nonce[7] >> 3) * 0x70;
    for (int i = 0; i < 16; i++)
        out[i] = (uint8_t)(((rp_key[i] + 0x18 + i) & 0xff) ^ nonce[i] ^ rp_seed_key[off + (size_t)i]);
}

void rp_ctrl_crypt(const uint8_t bright[16], const uint8_t ambassador[16], uint64_t counter, int encrypt, const uint8_t *in, uint8_t *out,
                   size_t n)
{
    uint8_t iv[16];
    rp_hmac_iv(ambassador, counter, iv);
    mbedtls_aes_context aes;
    size_t off = 0;
    mbedtls_aes_init(&aes);
    mbedtls_aes_setkey_enc(&aes, bright, 128);
    mbedtls_aes_crypt_cfb128(&aes, encrypt ? MBEDTLS_AES_ENCRYPT : MBEDTLS_AES_DECRYPT, n, &off, iv, in, out);
    mbedtls_aes_free(&aes);
}
