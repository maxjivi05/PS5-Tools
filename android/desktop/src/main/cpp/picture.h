#ifndef PS5T_PICTURE_H
#define PS5T_PICTURE_H

#include <stddef.h>
#include <stdint.h>

typedef struct picture picture;

typedef struct {
    int width;
    int height;
    const uint8_t *plane[3];
    int stride[3];
} picture_view;

picture *picture_open(void);
void picture_feed(picture *p, const uint8_t *data, size_t n);
int picture_next(picture *p, int timeout_ms, void (*use)(void *user, const picture_view *v), void *user);
void picture_close(picture *p);

#endif
