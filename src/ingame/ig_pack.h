#ifndef PS5T_IG_PACK_H
#define PS5T_IG_PACK_H

#include <stdint.h>

#define IGP_MAGIC 0x3150474eu
#define IGP_NONE 0xffffffffu
#define IGP_STATES_MAX 4u
#define IGP_BLOCK_MAX 256u
#define IGS_MAGIC 0x3153474eu

enum { IGP_WORK, IGP_NEWER, IGP_ADDED, IGP_OLDER, IGP_SCRATCH, IGP_ROLES };
enum { IGP_REAL, IGP_ADDED_LIST, IGP_LIST_KINDS };
enum { IGP_BLOCK, IGP_READ, IGP_WRITE, IGP_BIND_KINDS };
enum { IGS_UNIFORM_BUFFER = 1, IGS_SAMPLED_IMAGE, IGS_STORAGE_BUFFER, IGS_STORAGE_IMAGE };

typedef struct {
    uint32_t magic;
    uint32_t header_bytes;
    uint32_t file_bytes;
    uint32_t sum;
    uint32_t frame_w;
    uint32_t frame_h;
    uint32_t states;
    uint32_t image_count;
    uint32_t images_at;
    uint32_t shader_count;
    uint32_t shaders_at;
    uint32_t list_count;
    uint32_t lists_at;
    uint32_t pass_count;
    uint32_t passes_at;
    uint32_t bind_count;
    uint32_t binds_at;
    uint32_t block_bytes;
    uint32_t block_at;
    uint32_t phase_at;
    uint32_t reserved[4];
} igp_header;

typedef struct {
    uint16_t width;
    uint16_t height;
    uint8_t format;
    uint8_t role;
    uint16_t zero;
} igp_image;

typedef struct {
    uint32_t at;
    uint32_t bytes;
} igp_shader;

typedef struct {
    uint8_t kind;
    uint8_t state;
    uint16_t zero;
    uint32_t first_pass;
    uint32_t pass_count;
} igp_list;

typedef struct {
    uint16_t shader;
    uint16_t groups_x;
    uint16_t groups_y;
    uint16_t bind_count;
    uint32_t first_bind;
} igp_pass;

typedef struct {
    uint8_t binding;
    uint8_t kind;
    uint8_t edge;
    uint8_t nearest;
    uint16_t image;
    uint16_t zero;
} igp_bind;

typedef struct {
    uint8_t binding;
    uint8_t type;
    uint16_t stride;
    uint32_t offset;
} igs_binding;

typedef struct {
    uint32_t magic;
    uint32_t header_bytes;
    uint32_t code_bytes;
    uint32_t wave_size;
    uint32_t workgroup[3];
    uint32_t rsrc[3];
    uint32_t user_words;
    uint32_t table_user_word;
    uint32_t table_bytes;
    uint32_t address32_hi;
    uint32_t binding_count;
    uint32_t source_hash;
} igs_header;

_Static_assert(sizeof(igp_header) == 96, "pack header size");
_Static_assert(sizeof(igp_bind) == 8, "pack binding size");
_Static_assert(sizeof(igs_header) == 64, "shader header size");

static inline uint32_t igp_sum(const void *file, uint64_t bytes)
{
    const uint8_t *p = (const uint8_t *)file;
    uint32_t sum = 2166136261u;
    for (uint64_t i = 0; i < bytes; i++)
        sum = (sum ^ (i >= 12 && i < 16 ? 0u : p[i])) * 16777619u;
    return sum;
}

#endif
