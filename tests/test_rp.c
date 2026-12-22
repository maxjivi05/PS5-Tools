#include "../src/rp/rp.h"
#include "../src/rp/rp_crypt.h"
#include "../src/rp/rp_feedback.h"
#include "../src/rp/rp_proto.h"

#include "../src/rp/rp_session.h"

#include <arpa/inet.h>
#include <mbedtls/aes.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int fails;

static const uint8_t ecdh_hk[16] = {0xfc, 0x5d, 0x4b, 0xa0, 0x3a, 0x35, 0x3a, 0xbb, 0x6a, 0x7f, 0xac, 0x79, 0x1b, 0x17, 0xbb, 0x34};
static const uint8_t ecdh_priv[32] = {0x16, 0xe7, 0x5d, 0xcb, 0xda, 0x98, 0x55, 0xfb, 0x6b, 0xef, 0xdd, 0x8a, 0xa5, 0xf1, 0x6e, 0x7f, 0x46, 0xfd, 0xe1, 0xd2, 0x27, 0x97, 0x03, 0x60, 0x18, 0x72, 0xd8, 0x4b, 0x15, 0x38, 0xd9, 0x00};
static const uint8_t ecdh_sig[32] = {0x99, 0xb5, 0xcb, 0xb5, 0x37, 0x18, 0x0b, 0xfc, 0x55, 0xda, 0x43, 0x7f, 0x44, 0x76, 0xa8, 0x17, 0xc9, 0x37, 0xfe, 0x56, 0x1b, 0x8a, 0xbe, 0x0c, 0x41, 0x12, 0xab, 0x71, 0xf5, 0xa6, 0x8d, 0x29};
static const uint8_t ecdh_rpub[65] = {0x04, 0xdf, 0xef, 0x08, 0xbb, 0xa8, 0x56, 0xf2, 0xb4, 0x4b, 0x8a, 0x0e, 0x4f, 0x44, 0x20, 0x3f, 0x8e, 0x49, 0x3f, 0xee, 0xd4, 0x3c, 0xe9, 0x3a, 0xfe, 0x5c, 0x64, 0x67, 0x77, 0x20, 0x15, 0x7c, 0x59, 0x10, 0x15, 0x67, 0x94, 0xae, 0x5f, 0x02, 0x4a, 0xad, 0x0c, 0xce, 0xfa, 0x14, 0x15, 0x0a, 0xab, 0xee, 0x08, 0x0b, 0x14, 0x12, 0x76, 0xea, 0x3e, 0xc0, 0xd5, 0x65, 0xf4, 0x68, 0x77, 0xa3, 0xca};
static const uint8_t ecdh_rsig[32] = {0x13, 0xc5, 0x89, 0xe2, 0x3b, 0x72, 0x85, 0x24, 0xa9, 0x9f, 0x96, 0x80, 0x03, 0xa1, 0x81, 0x30, 0x59, 0x68, 0xf1, 0xbb, 0xb6, 0x4d, 0xc4, 0xa7, 0x6c, 0xce, 0xf6, 0x79, 0x4c, 0xeb, 0x2d, 0x98};
static const uint8_t ecdh_secret[32] = {0xb8, 0x1c, 0x61, 0x46, 0xe7, 0x49, 0x73, 0x8c, 0x96, 0x30, 0xca, 0x13, 0xff, 0x71, 0xe5, 0x9b, 0x3b, 0xf9, 0x41, 0x98, 0xd4, 0x67, 0xa5, 0xa2, 0xbc, 0x78, 0x04, 0x92, 0x81, 0x43, 0xec, 0x1d};
static const uint8_t ks_hk[16] = {0x83, 0xcf, 0x93, 0x1a, 0x6a, 0xa7, 0x69, 0xa6, 0xc4, 0x48, 0x5d, 0x19, 0xc1, 0x5c, 0xcc, 0x52};
static const uint8_t ks_secret[32] = {0x73, 0xc8, 0xd5, 0x49, 0xc4, 0xd9, 0xdb, 0x50, 0x2e, 0xc0, 0x44, 0xea, 0x33, 0x64, 0x8c, 0x6a, 0xc9, 0xf3, 0x6c, 0x41, 0xb6, 0xa0, 0x50, 0x4f, 0xe0, 0x93, 0xde, 0xfb, 0x61, 0x9b, 0x09, 0x73};
static const uint8_t ks_iv[16] = {0x2a, 0xe1, 0xbb, 0x3d, 0x84, 0xdc, 0x9a, 0xa9, 0xc3, 0x52, 0xa4, 0xcf, 0x3f, 0xfb, 0x8b, 0x72};
static const uint8_t ks_low[32] = {0x0f, 0x6d, 0x89, 0x85, 0x5b, 0xa7, 0x86, 0x74, 0x5b, 0xa1, 0xfe, 0x5c, 0x81, 0x19, 0x6c, 0xd5, 0x54, 0xc4, 0x1c, 0xca, 0xf6, 0xe9, 0x34, 0xa4, 0x89, 0x26, 0x98, 0xb0, 0x62, 0x12, 0xb3, 0x1a};
static const uint8_t ks_high[32] = {0x14, 0x31, 0x9f, 0xf8, 0xbe, 0x08, 0x17, 0xa4, 0xfc, 0x28, 0x49, 0x0b, 0x1e, 0x5f, 0x7b, 0x7e, 0xfa, 0xe9, 0x14, 0xde, 0xc6, 0xdf, 0xe7, 0x5d, 0xd6, 0x9c, 0x75, 0x3f, 0x94, 0x62, 0xd5, 0x2c};
static const uint8_t gm_key[16] = {0xb6, 0x4b, 0x1e, 0x65, 0x3f, 0xbb, 0xa7, 0xab, 0x80, 0xb3, 0x1e, 0x5a, 0x32, 0x4d, 0xec, 0xc0};
static const uint8_t gm_iv[16] = {0x7c, 0xc8, 0xd0, 0x19, 0x9e, 0xdf, 0xd8, 0xc3, 0xb5, 0x0f, 0x32, 0xee, 0x36, 0x33, 0x6a, 0x5a};
static const uint8_t gm_buf[259] = {0x03, 0x00, 0x18, 0x00, 0x19, 0x00, 0x02, 0x50, 0x21, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x69, 0xa0, 0x00, 0xf9, 0xf8, 0x98, 0x24, 0xda, 0x56, 0x0b, 0x74, 0xec, 0x68, 0x15, 0xd3, 0x1f, 0x85, 0x43, 0xaa, 0xd3, 0xcd, 0xb8, 0x50, 0x2e, 0x90, 0xa4, 0xb0, 0x85, 0xf3, 0xbe, 0x9a, 0x47, 0x97, 0xc1, 0xab, 0x5f, 0xa5, 0xfd, 0x62, 0x5c, 0x26, 0x1a, 0x54, 0x36, 0x72, 0x30, 0xc3, 0x2b, 0xe0, 0x2c, 0x5a, 0x86, 0x07, 0xf5, 0xdc, 0x12, 0x55, 0xb4, 0x8e, 0x17, 0x5b, 0xe4, 0x7f, 0x96, 0x55, 0x86, 0xf0, 0xfb, 0x45, 0xe2, 0xf8, 0xe8, 0x7d, 0x5f, 0x3a, 0x8b, 0xb0, 0x64, 0x6c, 0x54, 0xf6, 0x8c, 0x4e, 0xa4, 0x12, 0xa3, 0x26, 0x7f, 0x22, 0x5b, 0x19, 0x98, 0xba, 0xd4, 0xad, 0x9f, 0x5f, 0x63, 0xaf, 0x1f, 0x97, 0x8c, 0x17, 0x49, 0xa3, 0x30, 0x71, 0xd2, 0xb0, 0x49, 0x2c, 0x75, 0xa2, 0x89, 0xda, 0x50, 0xfd, 0x9b, 0x08, 0x41, 0x98, 0x2d, 0x8c, 0x0b, 0x92, 0x79, 0xae, 0x60, 0x23, 0x83, 0xef, 0x5c, 0xda, 0xce, 0x71, 0x08, 0x2d, 0x0b, 0x17, 0x62, 0x56, 0x48, 0xc5, 0xe2, 0x0f, 0x22, 0x1d, 0xdc, 0xcc, 0xc2, 0x82, 0xa6, 0x8e, 0xec, 0x1e, 0x04, 0x0c, 0x08, 0xaa, 0xa2, 0x80, 0x6c, 0x4f, 0xd3, 0x6f, 0xc1, 0x9b, 0x76, 0x9a, 0x58, 0xaa, 0x25, 0x56, 0xef, 0xf2, 0xfd, 0x77, 0xf0, 0x32, 0x4e, 0x83, 0xe2, 0x30, 0x25, 0xa5, 0x5a, 0xf1, 0xdf, 0xc8, 0x75, 0xa2, 0xb6, 0x2b, 0xfd, 0xac, 0xbc, 0x63, 0x09, 0xa1, 0xcc, 0x2b, 0xf5, 0x46, 0xef, 0x49, 0x83, 0x8f, 0x0b, 0xc1, 0x47, 0xac, 0x5a, 0x00, 0x2e, 0xec, 0x1c, 0xd0, 0x0a, 0x66, 0xb5, 0xee, 0x9e, 0xad, 0xc9, 0x64, 0x2d, 0xcb, 0x98, 0x0f, 0x43, 0xa6, 0xe1, 0x4c, 0xe7, 0x9f, 0x2d, 0xab, 0x94, 0x01, 0xd7, 0x52, 0x84, 0x19};
static const uint8_t gk_key[16] = {0xbe, 0xeb, 0xa0, 0xf0, 0x3d, 0x05, 0x70, 0x7d, 0x3a, 0xc7, 0x3c, 0xd7, 0x32, 0xb9, 0x48, 0x01};
static const uint8_t gk_iv[16] = {0xe8, 0x71, 0x87, 0xe7, 0x63, 0xe0, 0xdf, 0x46, 0x3d, 0xc2, 0x02, 0x4a, 0x2c, 0xd2, 0x9c, 0x45};
static const uint8_t gk_want[16] = {0xe3, 0xdb, 0x92, 0xd9, 0xdd, 0xd3, 0x68, 0x99, 0xae, 0xfd, 0x9b, 0x15, 0xe1, 0xa6, 0x87, 0x8b};

#define CHECK(cond)                                                \
    do {                                                           \
        if (!(cond)) {                                             \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); \
            fails++;                                               \
        }                                                          \
    } while (0)

static void unhex(const char *s, uint8_t *out)
{
    for (size_t i = 0; s[i * 2]; i++) {
        unsigned v;
        sscanf(s + i * 2, "%2x", &v);
        out[i] = (uint8_t)v;
    }
}

static void test_vectors(void)
{
    uint8_t seed[16], want[16];
    rp_regist_seed(78703893, 0x1e, seed);
    unhex("e29d644c141b9d617431a56d34cfc17f", want);
    CHECK(memcmp(seed, want, 16) == 0);
    uint8_t nonce[16], iv[16];
    unhex("3e7e7a825973adab2f694346bd44dab5", nonce);
    unhex("9044408273f8044dca767b5a16394d64", want);
    rp_hmac_iv(nonce, 0, iv);
    CHECK(memcmp(iv, want, 16) == 0);
}

static void test_wake(void)
{
    uint8_t key[16] = {0};
    memcpy(key, "1a2b3c4d", 8);
    CHECK(rp_wake_credential(key) == 0x1a2b3c4dULL);
    char pkt[256];
    size_t n = rp_ddp_wake_packet(rp_wake_credential(key), pkt, sizeof(pkt));
    CHECK(n > 0 && pkt[n - 1] == 0);
    CHECK(strstr(pkt, "user-credential:439041101\n") != NULL);
    CHECK(strstr(pkt, "model:w\n") != NULL);
    memset(key, 0, sizeof(key));
    CHECK(rp_wake_credential(key) == 0);
}

static void test_ddp(void)
{
    const char reply[] = "HTTP/1.1 620 Server Standby\nhost-id:B40AD83C2154\nhost-type:PS5\nhost-name:PS5-302\nhost-request-port:997\n"
                         "device-discovery-protocol-version:00030010\nsystem-version:13200006\n";
    rp_ddp_info info;
    CHECK(rp_ddp_parse(reply, sizeof(reply), &info) == RP_OK);
    CHECK(info.status == 620);
    CHECK(strcmp(info.host_name, "PS5-302") == 0 && strcmp(info.host_id, "B40AD83C2154") == 0);
    CHECK(strcmp(info.system_version, "13200006") == 0);
    CHECK(rp_ddp_parse("garbage", 7, &info) != RP_OK);
    char pkt[128];
    size_t n = rp_ddp_search_packet(pkt, sizeof(pkt));
    CHECK(n == strlen("SRCH * HTTP/1.1\ndevice-discovery-protocol-version:00030010\n") + 1);
}

static size_t fake_reply(uint32_t pin, const uint8_t nonce[16], const char *plain, uint8_t *out)
{
    uint8_t seed[16], iv[16];
    rp_regist_seed(pin, 1, seed);
    rp_hmac_iv(nonce, 0, iv);
    int hn = sprintf((char *)out, "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\n\r\n", strlen(plain));
    mbedtls_aes_context aes;
    size_t off = 0;
    mbedtls_aes_init(&aes);
    mbedtls_aes_setkey_enc(&aes, seed, 128);
    mbedtls_aes_crypt_cfb128(&aes, MBEDTLS_AES_ENCRYPT, strlen(plain), &off, iv, (const uint8_t *)plain, out + hn);
    mbedtls_aes_free(&aes);
    return (size_t)hn + strlen(plain);
}

static void test_regist(void)
{
    uint8_t nonce[16];
    unhex("3e7e7a825973adab2f694346bd44dab5", nonce);
    uint8_t req[1024];
    size_t n = rp_regist_request("AAAAAAAAAAA=", 12345678, nonce, req, sizeof(req));
    CHECK(n > 480);
    CHECK(memcmp(req, "POST /sie/ps5/rp/sess/rgst HTTP/1.1\r\n", 37) == 0);
    const char *body = strstr((const char *)req, "\r\n\r\n");
    CHECK(body && strstr((const char *)req, "Content-Length: ") != NULL);
    if (body) {
        const uint8_t *pad = (const uint8_t *)body + 4;
        CHECK(pad[0] == 'A' && pad[0x18d] == 'A');
        CHECK(pad[0xc7] != 'A' || pad[0xc8] != 'A');
    }
    uint8_t resp[1024];
    size_t rn = fake_reply(12345678, nonce, "PS5-RegistKey: 3161326233633464\r\nRP-Key: 00112233445566778899aabbccddeeff\r\nPS5-Mac: b40ad83c2154\r\nPS5-Nickname: PS5-302\r\n", resp);
    rp_creds c;
    char reason[16];
    CHECK(rp_regist_parse(resp, rn, 12345678, nonce, &c, reason) == RP_OK);
    CHECK(memcmp(c.regist_key, "1a2b3c4d", 8) == 0 && c.regist_key[8] == 0);
    CHECK(c.rp_key[0] == 0x00 && c.rp_key[15] == 0xff);
    CHECK(strcmp(c.nickname, "PS5-302") == 0);
    CHECK(rp_wake_credential(c.regist_key) == 0x1a2b3c4dULL);
    CHECK(rp_regist_parse(resp, rn, 87654321, nonce, &c, reason) == RP_E_REFUSED && strcmp(reason, "80108b09") == 0);
    const char denied[] = "HTTP/1.1 403 Forbidden\r\nRP-Application-Reason: 80108b10\r\n\r\n";
    CHECK(rp_regist_parse((const uint8_t *)denied, sizeof(denied) - 1, 1, nonce, &c, reason) == RP_E_REFUSED && strcmp(reason, "80108b10") == 0);
    CHECK(rp_regist_parse((const uint8_t *)"HTTP", 4, 1, nonce, &c, reason) == RP_E_BAD);
}

static void test_stream_crypto(void)
{
    rp_ecdh e;
    CHECK(rp_ecdh_from_private(&e, ecdh_priv) == 0);
    uint8_t sig[32], secret[32];
    rp_ecdh_sign(ecdh_hk, e.pub, sig);
    CHECK(memcmp(sig, ecdh_sig, 32) == 0);
    CHECK(rp_ecdh_derive(&e, ecdh_rpub, ecdh_rsig, ecdh_hk, secret) == 0);
    CHECK(memcmp(secret, ecdh_secret, 32) == 0);
    uint8_t bad[32];
    memcpy(bad, ecdh_rsig, 32);
    bad[0] ^= 1;
    CHECK(rp_ecdh_derive(&e, ecdh_rpub, bad, ecdh_hk, secret) != 0);
    rp_ecdh fresh;
    CHECK(rp_ecdh_generate(&fresh) == 0 && fresh.pub[0] == 4);

    rp_gk g;
    rp_gk_init(&g, 42, ks_hk, ks_secret);
    CHECK(memcmp(g.iv, ks_iv, 16) == 0);
    uint8_t ks[32];
    rp_gk_stream(&g, 0x30, ks, 32);
    CHECK(memcmp(ks, ks_low, 32) == 0);
    rp_gk_stream(&g, (1ULL << 32) + 0x420, ks, 32);
    CHECK(memcmp(ks, ks_high, 32) == 0);
    uint8_t whole[64] = {0}, part[20] = {0};
    rp_gk_apply(&g, 0, whole, 64);
    rp_gk_apply(&g, 13, part, 20);
    CHECK(memcmp(part, whole + 13, 20) == 0);
    rp_gk_free(&g);

    uint8_t zero[16] = {0}, tag[4];
    rp_gk_init_raw(&g, zero, gm_iv, zero);
    memcpy(g.gmac_key, gm_key, 16);
    rp_gk_gmac(&g, 0x69a0, gm_buf, sizeof(gm_buf), tag);
    CHECK(tag[0] == 0x6f && tag[1] == 0x81 && tag[2] == 0x10 && tag[3] == 0x97);
    rp_gk_free(&g);
    rp_gk_init_raw(&g, zero, gm_iv, zero);
    memcpy(g.gmac_key, gm_key, 16);
    rp_gk_gmac(&g, (1ULL << 32) + 0x420, gm_buf, sizeof(gm_buf), tag);
    CHECK(tag[0] == 0x4a && tag[1] == 0x30 && tag[2] == 0x98 && tag[3] == 0x10);
    rp_gk_free(&g);

    uint8_t gk[16];
    rp_gk_gmac_key(1, gk_key, gk_iv, gk);
    CHECK(memcmp(gk, gk_want, 16) == 0);

    uint8_t nonce[16], amb[16], bright[16], plain[24] = "regist key padding\0\0\0\0", enc[24], dec[24];
    for (int i = 0; i < 16; i++)
        nonce[i] = (uint8_t)(i * 17 + 3);
    rp_ctrl_ambassador(nonce, amb);
    rp_ctrl_bright(gk_key, nonce, bright);
    rp_ctrl_crypt(bright, amb, 5, 1, plain, enc, sizeof(plain));
    rp_ctrl_crypt(bright, amb, 5, 0, enc, dec, sizeof(plain));
    CHECK(memcmp(dec, plain, sizeof(plain)) == 0 && memcmp(enc, plain, sizeof(plain)) != 0);
}

static void test_feedback(void)
{
    rp_history h;
    memset(&h, 0, sizeof(h));
    rp_pad idle = {0}, down = {0}, shown = {0};
    down.buttons = RP_BTN_CROSS;
    uint8_t out[128];
    size_t n = 0;
    uint8_t count = 0;
    CHECK(rp_history_next(&h, &shown, &down, out, sizeof(out), &n, &count) == 1);
    static const uint8_t press[3] = {0x80, 0x88, 0xff};
    CHECK(n == 3 && count == 1 && memcmp(out, press, 3) == 0);
    CHECK(rp_history_next(&h, &shown, &down, out, sizeof(out), &n, &count) == 0);
    CHECK(rp_history_next(&h, &shown, &idle, out, sizeof(out), &n, &count) == 1);
    static const uint8_t both[6] = {0x80, 0x88, 0x00, 0x80, 0x88, 0xff};
    CHECK(n == 6 && count == 2 && memcmp(out, both, 6) == 0);
    CHECK(rp_history_next(&h, &shown, &idle, out, sizeof(out), &n, &count) == 0);
    rp_pad trig = {0};
    trig.l2 = 0xff;
    CHECK(rp_history_next(&h, &shown, &trig, out, sizeof(out), &n, &count) == 1);
    CHECK(out[0] == 0x80 && out[1] == 0x86 && out[2] == 0xff);
    rp_pad rtrig = {0};
    rtrig.r2 = 0xff;
    CHECK(rp_history_next(&h, &shown, &rtrig, out, sizeof(out), &n, &count) == 1 && out[1] == 0x86 && out[2] == 0x00);
    CHECK(rp_history_next(&h, &shown, &rtrig, out, sizeof(out), &n, &count) == 1);
    CHECK(out[0] == 0x80 && out[1] == 0x87 && out[2] == 0xff && out[3] == 0x80 && out[4] == 0x86 && out[5] == 0x00);
    CHECK(rp_history_next(&h, &shown, &idle, out, sizeof(out), &n, &count) == 1);
    rp_pad ps = {0};
    ps.buttons = RP_BTN_PS;
    CHECK(rp_history_next(&h, &shown, &ps, out, sizeof(out), &n, &count) == 1);
    CHECK(out[0] == 0x80 && out[1] == 0xae && count == 7);
    CHECK(rp_history_next(&h, &shown, &ps, out, sizeof(out), &n, &count) == 0);
    rp_pad many = {.buttons = RP_BTN_L3 | RP_BTN_R3, .r2 = 9, .touch = 1, .touch_x = 100, .touch_y = 50};
    static const uint8_t order[5] = {0x8e, 0x01, 0xaf, 0xb0, 0x87};
    memset(&h, 0, sizeof(h));
    for (int i = 0; i < 5; i++)
        CHECK(rp_history_next(&h, &shown, &many, out, sizeof(out), &n, &count) == 1 && out[1] == order[i] && count == i + 1);
    CHECK(rp_history_next(&h, &shown, &many, out, sizeof(out), &n, &count) == 0 && memcmp(&shown, &many, sizeof(shown)) == 0);
    many.touch_x = 101;
    CHECK(rp_history_next(&h, &shown, &many, out, sizeof(out), &n, &count) == 1 && out[0] == 0xd0 && out[1] == 0x01);
    CHECK(rp_history_next(&h, &shown, &(rp_pad){.buttons = many.buttons, .r2 = 9}, out, sizeof(out), &n, &count) == 1 && out[0] == 0xc0 && out[1] == 0x01);
    uint8_t st[RP_STATE_SIZE];
    rp_pad stick = {0};
    stick.lx = -32767;
    rp_state_format(&stick, st);
    CHECK(st[0] == 0xa0 && st[1] == 0xff && st[2] == 0x7f && st[0x1b] == 1);
    CHECK(st[0x11] == 0x80 && st[0x12] == 0x01);
    CHECK((st[0xd] & 7) == 6);
}

static void test_proto(void)
{
    uint8_t buf[64];
    size_t n = rp_msg_simple(buf, sizeof(buf), RP_MSG_HEARTBEAT);
    CHECK(n == 2 && buf[0] == 0x08 && buf[1] == RP_MSG_HEARTBEAT);
    static const uint8_t bang[] = {0x08, 0x01, 0x1a, 0x06, 0x18, 0x01, 0x20, 0x01, 0x4a, 0x00};
    rp_msg m;
    CHECK(rp_msg_parse(bang, sizeof(bang), &m) == 0);
    CHECK(m.type == RP_MSG_BANG && m.key_accepted && m.version_accepted);
    static const uint8_t info[] = {0x08, 0x0d, 0x7a, 0x0b, 0x0a, 0x09, 0x08, 0x80, 0x0a, 0x10, 0xd0, 0x05, 0x1a, 0x01, 0x67};
    CHECK(rp_msg_parse(info, sizeof(info), &m) == 0);
    CHECK(m.type == RP_MSG_STREAMINFO && m.nres == 1 && m.res[0].width == 1280 && m.res[0].height == 720 && m.res[0].header_len == 1);
    static const uint8_t bad[] = {0x08, 0x0d, 0x7a, 0x40};
    CHECK(rp_msg_parse(bad, sizeof(bad), &m) == -1);
    n = rp_msg_corrupt(buf, sizeof(buf), 5, 7);
    static const uint8_t corrupt[] = {0x08, 0x05, 0x32, 0x04, 0x08, 0x05, 0x10, 0x07};
    CHECK(n == sizeof(corrupt) && memcmp(buf, corrupt, n) == 0);
}

static void test_dualsense(void)
{
    uint8_t buf[64];
    size_t n = rp_msg_controller(buf, sizeof(buf), RP_CONTROLLER_DUALSENSE);
    static const uint8_t ds[] = {0x08, 0x15, 0xb2, 0x01, 0x04, 0x10, 0x01, 0x18, 0x06};
    CHECK(n == sizeof(ds) && memcmp(buf, ds, n) == 0);
    n = rp_msg_controller(buf, sizeof(buf), RP_CONTROLLER_DUALSHOCK4);
    CHECK(n == sizeof(ds) && buf[8] == 0x02);
    static const uint8_t enable[] = {0x00, 0x40, 0x00};
    static const uint8_t connect[] = {0xa0, 0xab, 0x51, 0xbd, 0xd1, 0x7e, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00};
    CHECK(sizeof(rp_dualsense_enable) == 3 && memcmp(rp_dualsense_enable, enable, 3) == 0);
    CHECK(sizeof(rp_dualsense_connect) == 16 && memcmp(rp_dualsense_connect, connect, 16) == 0);
    CHECK(RP_CTRL_DUALSENSE_ENABLE == 0x13 && RP_CTRL_DUALSENSE_CONNECT == 0x11);

    uint8_t l = 9, r = 9;
    static const uint8_t rumble[] = {0x00, 0x80, 0xff};
    CHECK(rp_data_rumble(rumble, sizeof(rumble), &l, &r) == 0 && l == 0x80 && r == 0xff);
    l = r = 9;
    CHECK(rp_data_rumble(rumble, 2, &l, &r) == -1 && l == 9 && r == 9);
    CHECK(rp_data_rumble(NULL, 0, &l, &r) == -1);

    uint8_t trig[25];
    for (size_t i = 0; i < sizeof(trig); i++)
        trig[i] = (uint8_t)i;
    trig[1] = 0x26;
    trig[2] = 0x21;
    rp_triggers t;
    CHECK(rp_data_triggers(trig, sizeof(trig), &t) == 0);
    CHECK(t.type_left == 0x26 && t.type_right == 0x21);
    CHECK(t.left[0] == 5 && t.left[9] == 14 && t.right[0] == 15 && t.right[9] == 24);
    CHECK(rp_data_triggers(trig, 24, &t) == -1);

    uint8_t pcm[120];
    memset(pcm, 0, sizeof(pcm));
    CHECK(rp_haptics_level(pcm, sizeof(pcm), &l, &r) == 0 && l == 0 && r == 0);
    for (size_t i = 0; i < 30; i++) {
        int16_t lv = (int16_t)(i % 2 ? -16384 : 16384);
        int16_t rv = (int16_t)(i % 2 ? -32768 : 32767);
        pcm[i * 4] = (uint8_t)lv;
        pcm[i * 4 + 1] = (uint8_t)((uint16_t)lv >> 8);
        pcm[i * 4 + 2] = (uint8_t)rv;
        pcm[i * 4 + 3] = (uint8_t)((uint16_t)rv >> 8);
    }
    CHECK(rp_haptics_level(pcm, sizeof(pcm), &l, &r) == 0 && l == 255 && r == 255);
    for (size_t i = 0; i < 30; i++) {
        pcm[i * 4] = 0x00;
        pcm[i * 4 + 1] = 0x08;
        pcm[i * 4 + 2] = 0x40;
        pcm[i * 4 + 3] = 0x00;
    }
    CHECK(rp_haptics_level(pcm, sizeof(pcm), &l, &r) == 0 && l == 31 && r == 0);
    CHECK(rp_haptics_level(pcm, 6, &l, &r) == -1);
    CHECK(rp_haptics_level(pcm, 0, &l, &r) == -1);
}

static int late_listener(void)
{
    struct sockaddr_in sa = {.sin_family = AF_INET, .sin_port = htons(RP_PORT)};
    int one = 1, s = socket(AF_INET, SOCK_STREAM, 0);
    inet_pton(AF_INET, "127.0.0.77", &sa.sin_addr);
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (bind(s, (struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(s, 1) != 0) {
        close(s);
        return -1;
    }
    return s;
}

typedef struct {
    int refuse;
    uint8_t message[8];
} rest_console;

static void *serve_rest(void *arg)
{
    rest_console *r = arg;
    static const char ok[] = "HTTP/1.1 200 OK\r\nRP-Nonce: AgAAAAAAAAAAAAAAAAAAAA==\r\n\r\n";
    static const char busy[] = "HTTP/1.1 403 Forbidden\r\nRP-Application-Reason: 80108b10\r\n\r\n";
    char req[2048];
    int s = late_listener();
    if (s < 0)
        return NULL;
    for (int i = 0; i < (r->refuse ? 1 : 2); i++) {
        int c = accept(s, NULL, NULL);
        if (c < 0)
            break;
        const char *reply = r->refuse ? busy : ok;
        if (recv(c, req, sizeof(req), 0) > 0 && send(c, reply, strlen(reply), MSG_NOSIGNAL) > 0 && i == 1)
            (void)!recv(c, r->message, sizeof(r->message), MSG_WAITALL);
        close(c);
    }
    close(s);
    return NULL;
}

static void test_rest(void)
{
    static const uint8_t key[16] = {1}, want[8] = {0, 0, 0, 0, 0, 0x50, 0, 0};
    for (int refuse = 0; refuse < 2; refuse++) {
        rest_console r = {.refuse = refuse};
        char why[16];
        pthread_t t;
        CHECK(pthread_create(&t, NULL, serve_rest, &r) == 0);
        usleep(200000);
        int rc = rp_rest("127.0.0.77", key, key, why);
        pthread_join(t, NULL);
        CHECK(refuse ? rc == RP_E_REFUSED && strcmp(why, "80108b10") == 0 : rc == RP_OK && memcmp(r.message, want, 8) == 0);
    }
}

static void *reopen_port(void *arg)
{
    static const char ok[] = "HTTP/1.1 200 OK\r\nRP-Version: 1.0\r\n\r\n";
    char req[2048];
    usleep(300000);
    int s = late_listener();
    if (s < 0)
        return NULL;
    int c = accept(s, NULL, NULL);
    if (c >= 0 && recv(c, req, sizeof(req), 0) > 0)
        *(int *)arg = send(c, ok, sizeof(ok) - 1, MSG_NOSIGNAL) == (ssize_t)sizeof(ok) - 1;
    close(c);
    close(s);
    return NULL;
}

static void test_ctrl_port_reopens(void)
{
    static const uint8_t key[16] = {1}, nonce[16] = {2};
    int served = 0;
    char why[16];
    pthread_t t;
    rp_ctrl c;
    CHECK(pthread_create(&t, NULL, reopen_port, &served) == 0);
    CHECK(rp_ctrl_open(&c, "127.0.0.77", key, key, nonce, RP_CODEC_H264, why, 5000) == RP_OK);
    rp_ctrl_close(&c);
    pthread_join(t, NULL);
    CHECK(served);
    CHECK(rp_ctrl_open(&c, "127.0.0.77", key, key, nonce, RP_CODEC_H264, why, 200) == RP_E_NET && strcmp(why, "net") == 0);
    rp_ctrl_close(&c);
}

int main(void)
{
    test_feedback();
    test_proto();
    test_dualsense();
    test_stream_crypto();
    test_vectors();
    test_wake();
    test_ddp();
    test_regist();
    test_ctrl_port_reopens();
    test_rest();
    printf("rp tests: %s\n", fails ? "FAILED" : "passed");
    return fails ? 1 : 0;
}
