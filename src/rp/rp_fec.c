#include "rp_fec.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    uint8_t exp[512];
    uint8_t log[256];
} rp_gf;

static void rp_gf_init(rp_gf *gf)
{
    unsigned x = 1;
    for (int i = 0; i < 255; i++) {
        gf->exp[i] = (uint8_t)x;
        gf->log[x] = (uint8_t)i;
        x <<= 1;
        if (x & 0x100)
            x ^= 0x11d;
    }
    for (int i = 255; i < 512; i++)
        gf->exp[i] = gf->exp[i - 255];
    gf->log[0] = 0;
}

static uint8_t rp_gf_mul(const rp_gf *gf, uint8_t a, uint8_t b)
{
    if (!a || !b)
        return 0;
    return gf->exp[gf->log[a] + gf->log[b]];
}

static uint8_t rp_gf_inv(const rp_gf *gf, uint8_t a)
{
    return gf->exp[255 - gf->log[a]];
}

static uint8_t rp_fec_coef(const rp_gf *gf, int k, int m, int row, int col)
{
    if (row < k)
        return row == col;
    return rp_gf_inv(gf, (uint8_t)((row - k) ^ (m + col)));
}

static void rp_gf_addmul(const rp_gf *gf, uint8_t *dst, const uint8_t *src, uint8_t c, size_t n)
{
    if (!c)
        return;
    uint8_t table[256];
    table[0] = 0;
    for (int v = 1; v < 256; v++)
        table[v] = gf->exp[gf->log[v] + gf->log[c]];
    for (size_t i = 0; i < n; i++)
        dst[i] ^= table[src[i]];
}

static int rp_fec_shape_ok(int k, int m)
{
    return k >= 1 && m >= 0 && k + m <= RP_FEC_MAX_UNITS;
}

int rp_fec_encode(const uint8_t *const *src, uint8_t *const *parity, int k, int m, size_t unit_size)
{
    if (!rp_fec_shape_ok(k, m) || !src || (m && !parity))
        return -1;
    for (int j = 0; j < k; j++)
        if (!src[j])
            return -1;
    for (int i = 0; i < m; i++)
        if (!parity[i])
            return -1;
    rp_gf gf;
    rp_gf_init(&gf);
    for (int i = 0; i < m; i++) {
        memset(parity[i], 0, unit_size);
        for (int j = 0; j < k; j++)
            rp_gf_addmul(&gf, parity[i], src[j], rp_fec_coef(&gf, k, m, k + i, j), unit_size);
    }
    return 0;
}

static int rp_fec_invert(const rp_gf *gf, uint8_t *a, uint8_t *inv, int k)
{
    memset(inv, 0, (size_t)k * (size_t)k);
    for (int i = 0; i < k; i++)
        inv[i * k + i] = 1;
    for (int col = 0; col < k; col++) {
        int pivot = col;
        while (pivot < k && !a[pivot * k + col])
            pivot++;
        if (pivot == k)
            return -1;
        if (pivot != col) {
            for (int c = 0; c < k; c++) {
                uint8_t t = a[col * k + c];
                a[col * k + c] = a[pivot * k + c];
                a[pivot * k + c] = t;
                t = inv[col * k + c];
                inv[col * k + c] = inv[pivot * k + c];
                inv[pivot * k + c] = t;
            }
        }
        uint8_t scale = rp_gf_inv(gf, a[col * k + col]);
        for (int c = 0; c < k; c++) {
            a[col * k + c] = rp_gf_mul(gf, a[col * k + c], scale);
            inv[col * k + c] = rp_gf_mul(gf, inv[col * k + c], scale);
        }
        for (int r = 0; r < k; r++) {
            uint8_t factor = a[r * k + col];
            if (r == col || !factor)
                continue;
            for (int c = 0; c < k; c++) {
                a[r * k + c] ^= rp_gf_mul(gf, factor, a[col * k + c]);
                inv[r * k + c] ^= rp_gf_mul(gf, factor, inv[col * k + c]);
            }
        }
    }
    return 0;
}

int rp_fec_decode(uint8_t *const *units, const int *present, int k, int m, size_t unit_size)
{
    if (!units || !present || !rp_fec_shape_ok(k, m))
        return -1;
    int missing_sources = 0, survivors = 0;
    for (int i = 0; i < k + m; i++) {
        if (present[i])
            survivors++;
        else if (i < k)
            missing_sources++;
    }
    if (!missing_sources)
        return 0;
    if (survivors < k)
        return -1;
    for (int i = 0; i < k + m; i++)
        if (!units[i])
            return -1;
    int rows[RP_FEC_MAX_UNITS];
    for (int i = 0, n = 0; i < k + m && n < k; i++)
        if (present[i])
            rows[n++] = i;
    size_t cells = (size_t)k * (size_t)k;
    uint8_t *a = malloc(cells * 2);
    if (!a)
        return -1;
    uint8_t *inv = a + cells;
    rp_gf gf;
    rp_gf_init(&gf);
    for (int r = 0; r < k; r++)
        for (int c = 0; c < k; c++)
            a[r * k + c] = rp_fec_coef(&gf, k, m, rows[r], c);
    int rc = rp_fec_invert(&gf, a, inv, k);
    if (rc == 0) {
        for (int s = 0; s < k; s++) {
            if (present[s])
                continue;
            memset(units[s], 0, unit_size);
            for (int j = 0; j < k; j++)
                rp_gf_addmul(&gf, units[s], units[rows[j]], inv[s * k + j], unit_size);
        }
    }
    free(a);
    return rc;
}
