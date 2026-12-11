#include "rp.h"
#include "rp_keys.h"
#include "rp_net.h"

#include <mbedtls/aes.h>
#include <mbedtls/md.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define RP_PADDING 480
#define RP_LISTEN_WAIT_MS 1000
#define RP_CLIENT_TYPE "dabfa2ec873de5839bee8d3f4c0239c4282c07c25c6077a2931afcf0adc0d34f"

static const uint8_t rp_hmac_key[16] = {0x46, 0x46, 0x87, 0xb3, 0x49, 0xca, 0x8c, 0xe8, 0x59, 0xc5, 0x27, 0x0f, 0x5d, 0x7a, 0x69, 0xd6};

void rp_hmac_iv(const uint8_t nonce[16], uint64_t counter, uint8_t iv[16])
{
    uint8_t msg[24], mac[32];
    memcpy(msg, nonce, 16);
    for (int i = 0; i < 8; i++)
        msg[16 + i] = (uint8_t)(counter >> (56 - 8 * i));
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), rp_hmac_key, sizeof(rp_hmac_key), msg, sizeof(msg), mac);
    memcpy(iv, mac, 16);
}

void rp_regist_seed(uint32_t pin, int init_off, uint8_t seed[16])
{
    for (int i = 0; i < 16; i++)
        seed[i] = rp_init_key[(i * 0x20 + init_off) % (int)sizeof(rp_init_key)];
    seed[12] ^= (uint8_t)(pin >> 24);
    seed[13] ^= (uint8_t)(pin >> 16);
    seed[14] ^= (uint8_t)(pin >> 8);
    seed[15] ^= (uint8_t)pin;
}

static void cfb(const uint8_t key[16], const uint8_t iv0[16], int mode, const uint8_t *in, uint8_t *out, size_t n)
{
    mbedtls_aes_context aes;
    uint8_t iv[16];
    size_t off = 0;
    memcpy(iv, iv0, 16);
    mbedtls_aes_init(&aes);
    mbedtls_aes_setkey_enc(&aes, key, 128);
    mbedtls_aes_crypt_cfb128(&aes, mode, n, &off, iv, in, out);
    mbedtls_aes_free(&aes);
}

size_t rp_regist_request(const char *account_b64, uint32_t pin, const uint8_t nonce[16], uint8_t *out, size_t cap)
{
    uint8_t pad[RP_PADDING];
    memset(pad, 'A', sizeof(pad));
    int init_off = pad[0x18d] & 0x1f;
    int aero_off = pad[0] >> 3;
    uint8_t aero[16];
    for (int i = 0; i < 16; i++)
        aero[i] = (uint8_t)((nonce[i] ^ rp_aero_key[i * 0x20 + aero_off]) + 0xd3 + i);
    memcpy(pad + 0xc7, aero + 8, 8);
    memcpy(pad + 0x191, aero, 8);
    uint8_t seed[16], iv[16];
    rp_regist_seed(pin, init_off, seed);
    rp_hmac_iv(nonce, 0, iv);
    char plain[256];
    int pn = snprintf(plain, sizeof(plain), "Client-Type: %s\r\nNp-AccountId: %s\r\n", RP_CLIENT_TYPE, account_b64);
    if (pn <= 0 || (size_t)pn >= sizeof(plain))
        return 0;
    size_t body = RP_PADDING + (size_t)pn;
    char head[256];
    int hn = snprintf(head, sizeof(head),
                      "POST /sie/ps5/rp/sess/rgst HTTP/1.1\r\nHOST: 10.0.2.15\r\nUser-Agent: remoteplay Windows\r\n"
                      "Connection: close\r\nContent-Length: %zu\r\nRP-Version: 1.0\r\n\r\n",
                      body);
    if (hn <= 0 || (size_t)hn + body > cap)
        return 0;
    memcpy(out, head, (size_t)hn);
    memcpy(out + hn, pad, RP_PADDING);
    cfb(seed, iv, MBEDTLS_AES_ENCRYPT, (const uint8_t *)plain, out + hn + RP_PADDING, (size_t)pn);
    return (size_t)hn + body;
}

static const char *find_bytes(const char *hay, size_t n, const char *needle)
{
    size_t k = strlen(needle);
    for (size_t i = 0; i + k <= n; i++)
        if (memcmp(hay + i, needle, k) == 0)
            return hay + i;
    return NULL;
}

static int header(const char *head, size_t n, const char *name, char *out, size_t cap)
{
    size_t k = strlen(name);
    const char *p = head, *end = head + n;
    while (p < end) {
        const char *eol = find_bytes(p, (size_t)(end - p), "\r\n");
        if (!eol)
            eol = end;
        if ((size_t)(eol - p) > k + 1 && strncasecmp(p, name, k) == 0 && p[k] == ':') {
            const char *v = p + k + 1;
            while (v < eol && *v == ' ')
                v++;
            size_t len = (size_t)(eol - v);
            if (len >= cap)
                len = cap - 1;
            memcpy(out, v, len);
            out[len] = 0;
            return 0;
        }
        p = eol + 2;
    }
    return -1;
}

static int unhex16(const char *hex, uint8_t out[16])
{
    char padded[33];
    size_t n = strlen(hex);
    if (n == 0 || n > 32)
        return -1;
    memcpy(padded, hex, n);
    memset(padded + n, '0', 32 - n);
    padded[32] = 0;
    for (int i = 0; i < 16; i++) {
        unsigned v;
        if (sscanf(padded + i * 2, "%2x", &v) != 1)
            return -1;
        out[i] = (uint8_t)v;
    }
    return 0;
}

int rp_regist_parse(const uint8_t *resp, size_t n, uint32_t pin, const uint8_t nonce[16], rp_creds *out, char reason[16])
{
    reason[0] = 0;
    const char *text = (const char *)resp;
    const char *sep = find_bytes(text, n, "\r\n\r\n");
    if (n < 12 || memcmp(text, "HTTP/1.", 7) != 0 || !sep)
        return RP_E_BAD;
    int status = atoi(text + 9);
    size_t head = (size_t)(sep - text);
    if (status != 200) {
        if (header(text, head, "RP-Application-Reason", reason, 16) != 0)
            snprintf(reason, 16, "http%d", status);
        return RP_E_REFUSED;
    }
    size_t blen = n - head - 4;
    if (blen == 0 || blen > 4096)
        return RP_E_BAD;
    uint8_t seed[16], iv[16];
    rp_regist_seed(pin, 'A' & 0x1f, seed);
    rp_hmac_iv(nonce, 0, iv);
    char *plain = malloc(blen + 1);
    if (!plain)
        return RP_E_BAD;
    cfb(seed, iv, MBEDTLS_AES_DECRYPT, (const uint8_t *)sep + 4, (uint8_t *)plain, blen);
    plain[blen] = 0;
    char rk[40] = "", mk[40] = "";
    memset(out, 0, sizeof(*out));
    int ok = header(plain, blen, "PS5-RegistKey", rk, sizeof(rk)) == 0 && header(plain, blen, "RP-Key", mk, sizeof(mk)) == 0 &&
             unhex16(rk, out->regist_key) == 0 && unhex16(mk, out->rp_key) == 0;
    header(plain, blen, "PS5-Mac", out->mac, sizeof(out->mac));
    header(plain, blen, "PS5-Nickname", out->nickname, sizeof(out->nickname));
    free(plain);
    if (!ok) {
        snprintf(reason, 16, "80108b09");
        return RP_E_REFUSED;
    }
    return RP_OK;
}

int rp_regist(const char *host, const char *account_b64, uint32_t pin, rp_creds *out, char reason[16], int timeout_ms)
{
    reason[0] = 0;
    uint8_t nonce[16];
    if (rp_random(nonce, sizeof(nonce)) != 0)
        return RP_E_NET;
    char res[16];
    int rn = rp_udp_exchange(host, RP_PORT, RP_PORT, "SRC3", 4, res, sizeof(res), timeout_ms);
    if (rn < 4 || memcmp(res, "RES3", 4) != 0)
        return rn == RP_E_TIMEOUT || rn >= 0 ? RP_E_TIMEOUT : rn;
    uint8_t req[1024];
    size_t qn = rp_regist_request(account_b64, pin, nonce, req, sizeof(req));
    if (!qn)
        return RP_E_BAD;
    uint8_t resp[8192];
    int got = RP_E_REFUSED;
    for (int waited = 0; got == RP_E_REFUSED && waited <= timeout_ms; waited += RP_LISTEN_WAIT_MS) {
        if (waited)
            rp_sleep_ms(RP_LISTEN_WAIT_MS);
        got = rp_tcp_exchange(host, RP_PORT, req, qn, resp, sizeof(resp), timeout_ms);
    }
    if (got <= 0)
        return got == 0 ? RP_E_BAD : got;
    return rp_regist_parse(resp, (size_t)got, pin, nonce, out, reason);
}
