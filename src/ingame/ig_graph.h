#ifndef PS5T_IG_GRAPH_H
#define PS5T_IG_GRAPH_H

#include "ig_abi.h"
#include "ig_pace.h"
#include "ig_pack.h"
#include "ig_words.h"

#define IG_GRAPH_IMAGES 512u
#define IG_GRAPH_SHADERS 96u
#define IG_GRAPH_PASSES 2048u
#define IG_GRAPH_RING 5u
#define IG_IMAGE_ALIGN 0x10000u

typedef struct {
    const uint8_t *file;
    const igp_header *pack;
    const igp_image *images;
    const igp_shader *shaders;
    const igp_list *lists;
    const igp_pass *passes;
    const igp_bind *binds;
    uint32_t slots;
    uint32_t address32_hi;
    uint32_t block_at;
    uint32_t block_step;
    uint32_t ring_at;
    uint32_t ring_step;
    uint32_t ring_blocks;
    uint32_t ring_real;
    uint32_t added_step;
    uint64_t fixed_bytes;
    uint64_t images_bytes;
    uint64_t images_gpu;
    uint32_t code_at[IG_GRAPH_SHADERS];
    uint32_t image_at[IG_GRAPH_IMAGES];
    uint32_t table_at[IG_GRAPH_PASSES];
    uint8_t pass_flags[IG_GRAPH_PASSES];
    uint8_t uses[IGP_ROLES];
    uint16_t list_of[IGP_LIST_KINDS][IGP_STATES_MAX];
    uint32_t state;
    uint32_t place;
    uint32_t frames;
    uint32_t barrier_no;
    uint32_t frame_real;
    uint32_t frame_added;
    uint32_t frame_count;
} ig_lsfg;

typedef struct {
    const ig_image *newer;
    const ig_image *older;
    const ig_image *scratch;
    const ig_image *added;
    const float *phase;
    uint32_t count;
} ig_graph_io;

int ig_graph_check(const void *file, uint64_t bytes);
int ig_graph_open(ig_lsfg *g, const void *file, uint64_t bytes, uint32_t slots);
int ig_graph_reach(const ig_lsfg *g, uint64_t gpu);
int ig_graph_place(ig_lsfg *g, uint8_t *cpu, uint64_t gpu, uint64_t images_gpu);
void ig_graph_restart(ig_lsfg *g);
uint32_t ig_graph_frame(ig_lsfg *g, uint8_t *cpu, uint64_t gpu, const ig_graph_io *io);
uint32_t ig_graph_most_words(const ig_lsfg *g, uint32_t added);
int ig_graph_emit(ig_lsfg *g, uint64_t gpu, uint32_t i, ig_words *w);

#endif
