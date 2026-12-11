#include "rp.h"

#include <stdio.h>
#include <string.h>

static void hex(const uint8_t *b, size_t n, char *out)
{
    for (size_t i = 0; i < n; i++)
        snprintf(out + i * 2, 3, "%02x", b[i]);
}

static void clean(const char *in, char *out, size_t cap)
{
    size_t j = 0;
    for (size_t i = 0; in[i] && j + 1 < cap; i++)
        if ((unsigned char)in[i] >= 0x20 && in[i] != '"' && in[i] != '\\')
            out[j++] = in[i];
    out[j] = 0;
}

int rp_probe_json(const char *host, int timeout_ms, char *out, size_t cap)
{
    rp_ddp_info info;
    int rc = rp_ddp_probe(host, &info, timeout_ms);
    if (rc != RP_OK)
        return snprintf(out, cap, "{\"ok\":false,\"rc\":%d}", rc);
    char name[64], title[16];
    clean(info.host_name, name, sizeof(name));
    clean(info.title_id, title, sizeof(title));
    return snprintf(out, cap, "{\"ok\":true,\"status\":%d,\"awake\":%s,\"name\":\"%s\",\"type\":\"%s\",\"id\":\"%s\",\"fw\":\"%s\",\"title\":\"%s\"}",
                    info.status, info.status == 200 ? "true" : "false", name, info.host_type, info.host_id, info.system_version, title);
}

int rp_pair_json(const char *host, const char *account_b64, uint32_t pin, int timeout_ms, char *out, size_t cap)
{
    rp_creds c;
    char reason[16];
    int rc = rp_regist(host, account_b64, pin, &c, reason, timeout_ms);
    if (rc != RP_OK) {
        char r[16];
        clean(reason, r, sizeof(r));
        return snprintf(out, cap, "{\"ok\":false,\"rc\":%d,\"reason\":\"%s\"}", rc, r);
    }
    char rk[33], mk[33], mac[32], nick[64];
    hex(c.regist_key, 16, rk);
    hex(c.rp_key, 16, mk);
    clean(c.mac, mac, sizeof(mac));
    clean(c.nickname, nick, sizeof(nick));
    return snprintf(out, cap, "{\"ok\":true,\"regist_key\":\"%s\",\"rp_key\":\"%s\",\"mac\":\"%s\",\"nickname\":\"%s\"}", rk, mk, mac, nick);
}

int rp_key_from_hex(const char *hexkey, uint8_t key[16])
{
    if (!hexkey || strlen(hexkey) != 32)
        return -1;
    for (int i = 0; i < 16; i++) {
        unsigned v;
        if (sscanf(hexkey + i * 2, "%2x", &v) != 1)
            return -1;
        key[i] = (uint8_t)v;
    }
    return 0;
}
