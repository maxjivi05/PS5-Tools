#ifndef PS5T_IG_STUB_H
#define PS5T_IG_STUB_H

#include "ig_abi.h"

#define IG_STUB_MARK 0x5a5a425453474900ull
#define IG_STUB_MAX 1024u
#define IG_STUB_NAP_US 1000u
#define IG_STUB_ALONE 300u
#define IG_STUB_CLAIMED 700u
#define IG_REGION_ALIGN 0x20000u

enum {
    IG_STUB_ORIGINAL,
    IG_STUB_ENTER,
    IG_STUB_BASE,
    IG_STUB_CODE,
    IG_STUB_DATA_AT,
    IG_STUB_DATA,
    IG_STUB_GATE,
    IG_STUB_TOKEN,
    IG_STUB_ALLOC,
    IG_STUB_MAP,
    IG_STUB_UNMAP,
    IG_STUB_RELEASE,
    IG_STUB_SIZE,
    IG_STUB_SLEEP,
    IG_STUB_FLEX,
    IG_STUB_VALUES
};

enum { IG_GATE_WAITING = 1, IG_GATE_LEFT, IG_GATE_ENTERED };

enum { IG_CLAIM_NONE, IG_CLAIM_TAKEN, IG_CLAIM_GO, IG_CLAIM_LEAVE };

typedef struct {
    uint64_t token;
    uint32_t state;
    uint32_t waited;
    uint32_t claim;
    uint32_t flexible;
} ig_gate;

#endif
