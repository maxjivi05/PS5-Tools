#include "ig_stub.h"

#define VALUE(n)                                                          \
    ({                                                                    \
        uint64_t v_;                                                      \
        __asm__("movabsq %1, %0" : "=r"(v_) : "i"(IG_STUB_MARK + (n))); \
        v_;                                                               \
    })

typedef int64_t (*size_fn)(void);
typedef int32_t (*alloc_fn)(int64_t, int64_t, uint64_t, uint64_t, int32_t, int64_t *);
typedef int32_t (*map_fn)(uint64_t *, uint64_t, int32_t, int32_t, int64_t, uint64_t);
typedef int32_t (*unmap_fn)(uint64_t, uint64_t);
typedef int32_t (*release_fn)(int64_t, uint64_t);
typedef int32_t (*sleep_fn)(uint32_t);

#define PROT_CPU_RW 3

__asm__(".section .text.entry,\"ax\",@progbits\n"
        ".globl ig_stub_entry\n"
        "ig_stub_entry:\n"
        "    pushq %rbp\n"
        "    movq %rsp, %rbp\n"
        "    pushq %rdi\n"
        "    pushq %rsi\n"
        "    pushq %rdx\n"
        "    pushq %rcx\n"
        "    pushq %r8\n"
        "    pushq %r9\n"
        "    pushq %rax\n"
        "    pushq %r10\n"
        "    subq $128, %rsp\n"
        "    movups %xmm0, (%rsp)\n"
        "    movups %xmm1, 16(%rsp)\n"
        "    movups %xmm2, 32(%rsp)\n"
        "    movups %xmm3, 48(%rsp)\n"
        "    movups %xmm4, 64(%rsp)\n"
        "    movups %xmm5, 80(%rsp)\n"
        "    movups %xmm6, 96(%rsp)\n"
        "    movups %xmm7, 112(%rsp)\n"
        "    call ig_stub_target\n"
        "    movq %rax, %r11\n"
        "    movups (%rsp), %xmm0\n"
        "    movups 16(%rsp), %xmm1\n"
        "    movups 32(%rsp), %xmm2\n"
        "    movups 48(%rsp), %xmm3\n"
        "    movups 64(%rsp), %xmm4\n"
        "    movups 80(%rsp), %xmm5\n"
        "    movups 96(%rsp), %xmm6\n"
        "    movups 112(%rsp), %xmm7\n"
        "    addq $128, %rsp\n"
        "    popq %r10\n"
        "    popq %rax\n"
        "    popq %r9\n"
        "    popq %r8\n"
        "    popq %rcx\n"
        "    popq %rdx\n"
        "    popq %rsi\n"
        "    popq %rdi\n"
        "    popq %rbp\n"
        "    jmpq *%r11\n"
        ".text\n");

static inline void fence(void)
{
    __asm__ volatile("mfence" : : : "memory");
}

static __attribute__((noinline)) int place(uint64_t want, uint64_t bytes, int64_t phys)
{
    uint64_t got = want;
    if (((map_fn)VALUE(IG_STUB_MAP))(&got, bytes, PROT_CPU_RW, 0, phys, IG_PAGE) != 0)
        return 0;
    if (got == want)
        return 1;
    if (got)
        ((unmap_fn)VALUE(IG_STUB_UNMAP))(got, bytes);
    return 0;
}

static uint64_t meet(uint64_t data, uint64_t data_bytes)
{
    void *at = (void *)data;
    __asm__ volatile("rep stosb" : "+D"(at), "+c"(data_bytes) : "a"(0) : "memory");
    volatile ig_gate *gate = (volatile ig_gate *)VALUE(IG_STUB_GATE);
    gate->state = IG_GATE_WAITING;
    fence();
    gate->token = VALUE(IG_STUB_TOKEN);
    for (uint32_t i = 0; i < IG_STUB_CLAIMED; i++) {
        uint32_t claim = gate->claim;
        if (claim >= IG_CLAIM_GO || (claim == IG_CLAIM_NONE && i >= IG_STUB_ALONE))
            break;
        gate->waited = i;
        ((sleep_fn)VALUE(IG_STUB_SLEEP))(IG_STUB_NAP_US);
    }
    gate->state = IG_GATE_LEFT;
    fence();
    uint32_t claim = gate->claim;
    if (claim == IG_CLAIM_TAKEN)
        return VALUE(IG_STUB_ORIGINAL);
    if (claim != IG_CLAIM_GO)
        return 0;
    gate->state = IG_GATE_ENTERED;
    return VALUE(IG_STUB_ENTER);
}

__attribute__((used)) uint64_t ig_stub_target(void)
{
    uint64_t code_bytes = VALUE(IG_STUB_CODE), data_bytes = VALUE(IG_STUB_DATA), target = 0;
    uint64_t code = VALUE(IG_STUB_BASE), data = code + VALUE(IG_STUB_DATA_AT);
    int64_t phys = 0;
    if (!code_bytes)
        return VALUE(IG_STUB_ORIGINAL);
    if (((alloc_fn)VALUE(IG_STUB_ALLOC))(0, ((size_fn)VALUE(IG_STUB_SIZE))(), code_bytes + data_bytes, IG_REGION_ALIGN, 0, &phys) != 0)
        return VALUE(IG_STUB_ORIGINAL);
    if (place(code, code_bytes, phys)) {
        if (place(data, data_bytes, phys + (int64_t)code_bytes)) {
            target = meet(data, data_bytes);
            if (!target)
                ((unmap_fn)VALUE(IG_STUB_UNMAP))(data, data_bytes);
        }
        if (!target)
            ((unmap_fn)VALUE(IG_STUB_UNMAP))(code, code_bytes);
    }
    if (target)
        return target;
    ((release_fn)VALUE(IG_STUB_RELEASE))(phys, code_bytes + data_bytes);
    return VALUE(IG_STUB_ORIGINAL);
}
