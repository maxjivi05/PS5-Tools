#ifndef PS5T_LOSSLESS_FILE_H
#define PS5T_LOSSLESS_FILE_H

#include <stdint.h>

#define LOSSLESS_DLL_MAX (64u * 1024 * 1024)
#define LOSSLESS_PACK_MAX (0x2a0000u - 0x200000u)

enum { LOSSLESS_MAIN, LOSSLESS_VK, LOSSLESS_KINDS };

typedef struct {
    int kind;
    uint64_t size;
    char version[32];
    int lsfg3;
    int lsfg4;
    int convert3;
    int convert4;
} lossless_dll;

const char *lossless_name(int kind);
int lossless_is_pack(int fd);
int lossless_pack_ok(int fd);
int lossless_pack_sized(int fd, uint32_t width, uint32_t height);
const char *lossless_dll_read(int fd, lossless_dll *out);

#endif
