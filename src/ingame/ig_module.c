#include "ig_core.h"

#define STR2(x) #x
#define STR(x) STR2(x)

__asm__(".section .ig_head,\"ax\",@progbits\n"
        ".globl ig_image\n"
        "ig_image:\n"
        "    .quad " STR(0x3147493554355350) "\n"
        "    .long 1\n"
        "    .long ig_code_end - ig_image\n"
        "    .long ig_data_start - ig_image\n"
        "    .long ig_data_end - ig_image\n"
        "    .long ig_block - ig_image\n"
        "    .long ig_selftest - ig_image\n"
        "    .long ig_hook_flip - ig_image\n"
        "    .long ig_hook_register - ig_image\n"
        "    .long ig_hook_pad_read - ig_image\n"
        "    .long ig_hook_pad_state - ig_image\n"
        "    .balign 16\n"
        ".globl ig_selftest\n"
        "ig_selftest:\n"
        "    movl $" STR(0x49475354) ", %eax\n"
        "    ud2\n"
        ".text\n");

_Static_assert(IG_MAGIC == 0x3147493554355350ull && IG_ABI == 1 && IG_SELFTEST == 0x49475354, "image head constants");

void *memset(void *dst, int value, size_t n)
{
    void *d = dst;
    __asm__ volatile("rep stosb" : "+D"(d), "+c"(n) : "a"(value) : "memory");
    return dst;
}

void *memcpy(void *dst, const void *src, size_t n)
{
    void *d = dst;
    __asm__ volatile("rep movsb" : "+D"(d), "+S"(src), "+c"(n) : : "memory");
    return dst;
}
