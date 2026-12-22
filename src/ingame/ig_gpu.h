#ifndef PS5T_IG_GPU_H
#define PS5T_IG_GPU_H

#include "ig_abi.h"
#include "ig_words.h"

#define IG_CODE_WORDS 128

typedef enum { IG_COLOR_RGBA, IG_COLOR_BGRA, IG_COLOR_RGB10, IG_COLOR_PQ } ig_color;

typedef struct {
    uint64_t data;
    uint64_t meta;
    uint64_t reserved[2];
} ig_video_buffer;

typedef struct {
    uint32_t reserved0;
    uint32_t tiling;
    uint32_t aspect;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint64_t option;
    uint64_t format;
    uint64_t dcc_clear;
    uint32_t dcc_control;
    uint32_t reserved1;
} ig_video_attribute;

_Static_assert(offsetof(ig_video_attribute, width) == 0x0c, "attribute width");
_Static_assert(offsetof(ig_video_attribute, format) == 0x20, "attribute format");
_Static_assert(offsetof(ig_video_attribute, dcc_control) == 0x30, "attribute dcc");

typedef struct {
    uint64_t address[IG_BUFFERS];
    uint32_t count;
    uint32_t width;
    uint32_t height;
    ig_color color;
} ig_surface;

typedef struct {
    uint32_t *bottom;
    uint32_t *top;
    uint32_t *up;
    uint32_t *down;
    uint64_t grow;
    uint64_t grow_arg;
    uint32_t held;
} ig_command_buffer;

static inline void ig_flush(uint64_t at, size_t bytes)
{
    for (uint64_t p = at & ~63ull; p < at + bytes; p += 64)
        __asm__ volatile("clflush (%0)" : : "r"(p) : "memory");
    __asm__ volatile("mfence" : : : "memory");
}

ig_why ig_surface_read(ig_surface *s, const ig_video_buffer *buffers, uint32_t count, const ig_video_attribute *a);
ig_image ig_surface_image(const ig_surface *s, uint64_t address);
void ig_shader(uint32_t code[IG_CODE_WORDS]);
void ig_copy_shader(uint32_t code[IG_CODE_WORDS]);
void ig_emit_overlay(ig_words *w, const ig_image *to, uint64_t code, uint64_t pixels, uint32_t x, uint32_t y, uint32_t width, uint32_t height);
void ig_emit_copy(ig_words *w, const ig_image *from, const ig_image *to, uint64_t code);
void ig_convert(uint32_t *px, size_t count, ig_color color);

#endif
