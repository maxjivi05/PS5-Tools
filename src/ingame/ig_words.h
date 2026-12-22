#ifndef PS5T_IG_WORDS_H
#define PS5T_IG_WORDS_H

#include <stdint.h>

#define IG_BARRIER_WORDS 17u
#define IG_DONE_WORDS 8u
#define IG_CALL_WORDS 4u
#define IG_DISPATCH_WORDS(user, flush) (46u + ((user) ? 2u + (user) : 0u) + ((flush) ? 2u : 0u))

typedef enum { IG_F_RGBA8, IG_F_R8, IG_F_RGBA16F, IG_F_RG16F, IG_F_R16F, IG_F_RGB10A2, IG_F_COUNT } ig_format;

typedef struct {
    uint32_t *word;
    uint32_t count;
    uint32_t max;
    uint32_t overflow;
} ig_words;

typedef struct {
    uint64_t address;
    uint64_t bytes;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint8_t format;
    uint8_t tiled;
} ig_image;

typedef struct {
    uint64_t code;
    const uint32_t *user;
    uint32_t user_count;
    uint32_t rsrc[3];
    uint32_t group[3];
    uint32_t x;
    uint32_t y;
    uint32_t wave32;
    uint32_t flush;
} ig_dispatch;

uint64_t ig_tiled_bytes(uint32_t width, uint32_t height);
uint64_t ig_tiled_offset(uint32_t width, uint32_t x, uint32_t y);
int ig_image_linear(ig_image *image, uint32_t format, uint32_t width, uint32_t height);
ig_image ig_image_tiled(uint64_t address, uint32_t format, uint32_t width, uint32_t height);
void ig_describe_image(uint32_t out[8], const ig_image *image);
void ig_describe_sampled(uint32_t out[12], const ig_image *image, int nearest, int zero_edge);
void ig_describe_block(uint32_t out[4], uint64_t address, uint32_t bytes);
void ig_emit_barrier(ig_words *w, uint64_t fence, uint32_t value);
void ig_emit_done(ig_words *w, uint64_t marker, uint32_t value);
void ig_emit_call(ig_words *w, uint64_t target, uint32_t words);
void ig_emit_dispatch(ig_words *w, const ig_dispatch *d);

#endif
