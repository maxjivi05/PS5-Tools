#include "picture.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define SIDE 32
#define BLOCK 16

typedef struct {
    uint8_t bytes[4096];
    size_t bits;
} bits;

static void put(bits *b, unsigned value, int n)
{
    while (n-- > 0) {
        if (value >> n & 1)
            b->bytes[b->bits / 8] |= (uint8_t)(0x80 >> b->bits % 8);
        b->bits++;
    }
}

static void golomb(bits *b, unsigned value)
{
    int n = 0;
    while ((value + 1) >> (n + 1))
        n++;
    put(b, 0, n);
    put(b, value + 1, n + 1);
}

static void align(bits *b)
{
    b->bits = (b->bits + 7) / 8 * 8;
}

static size_t unit(const bits *b, uint8_t head, uint8_t *out)
{
    size_t n = 0;
    int zeros = 0;
    memcpy(out, "\0\0\0\1", 4);
    n = 4;
    out[n++] = head;
    for (size_t i = 0; i < b->bits / 8; i++) {
        if (zeros == 2 && b->bytes[i] <= 3) {
            out[n++] = 3;
            zeros = 0;
        }
        zeros = b->bytes[i] ? 0 : zeros + 1;
        out[n++] = b->bytes[i];
    }
    return n;
}

static uint8_t sample(int plane, int x, int y)
{
    return (uint8_t)(16 + plane * 40 + (x * 3 + y * 5) % 100);
}

static size_t clip(uint8_t *out)
{
    bits sps = {0}, pps = {0}, slice = {0};
    put(&sps, 66 << 16 | 0xc0 << 8 | 10, 24);
    golomb(&sps, 0);
    golomb(&sps, 0);
    golomb(&sps, 2);
    golomb(&sps, 0);
    put(&sps, 0, 1);
    golomb(&sps, SIDE / BLOCK - 1);
    golomb(&sps, SIDE / BLOCK - 1);
    put(&sps, 0x18 | 1, 5);
    align(&sps);

    golomb(&pps, 0);
    golomb(&pps, 0);
    put(&pps, 0, 2);
    golomb(&pps, 0);
    golomb(&pps, 0);
    golomb(&pps, 0);
    put(&pps, 0, 3);
    golomb(&pps, 0);
    golomb(&pps, 0);
    golomb(&pps, 0);
    put(&pps, 0x9, 4);
    align(&pps);

    golomb(&slice, 0);
    golomb(&slice, 7);
    golomb(&slice, 0);
    put(&slice, 0, 4);
    golomb(&slice, 0);
    put(&slice, 0, 2);
    golomb(&slice, 0);
    golomb(&slice, 1);
    for (int by = 0; by < SIDE; by += BLOCK)
        for (int bx = 0; bx < SIDE; bx += BLOCK) {
            golomb(&slice, 25);
            align(&slice);
            for (int plane = 0; plane < 3; plane++) {
                int side = plane ? BLOCK / 2 : BLOCK;
                int x0 = plane ? bx / 2 : bx, y0 = plane ? by / 2 : by;
                for (int y = 0; y < side; y++)
                    for (int x = 0; x < side; x++)
                        put(&slice, sample(plane, x0 + x, y0 + y), 8);
            }
        }
    put(&slice, 1, 1);
    align(&slice);

    size_t n = unit(&sps, 0x67, out);
    n += unit(&pps, 0x68, out + n);
    return n + unit(&slice, 0x65, out + n);
}

typedef struct {
    int frames;
    int wrong;
} seen;

static void look(void *user, const picture_view *v)
{
    seen *s = user;
    s->frames++;
    s->wrong += v->width != SIDE || v->height != SIDE;
    for (int plane = 0; plane < 3 && !s->wrong; plane++)
        for (int y = 0; y < (plane ? SIDE / 2 : SIDE); y++)
            for (int x = 0; x < (plane ? SIDE / 2 : SIDE); x++)
                s->wrong += v->plane[plane][y * v->stride[plane] + x] != sample(plane, x, y);
}

typedef struct {
    picture *p;
    const uint8_t *data;
    size_t n;
} feeder;

static void *feed(void *arg)
{
    feeder *f = arg;
    struct timespec wait = {0, 100000000};
    nanosleep(&wait, NULL);
    picture_feed(f->p, (const uint8_t *)"\0\0\1\x65junk", 8);
    picture_feed(f->p, f->data, f->n);
    return NULL;
}

int main(void)
{
    static uint8_t data[8192];
    size_t n = clip(data);
    seen s = {0, 0};
    picture *p = picture_open();
    if (!p)
        return 1;
    int idle = picture_next(p, 50, look, &s);
    feeder f = {p, data, n};
    pthread_t thread;
    pthread_create(&thread, NULL, feed, &f);
    int fresh = picture_next(p, 5000, look, &s);
    pthread_join(thread, NULL);
    int old = picture_next(p, 50, look, &s);
    picture_close(p);
    int ok = idle != 0 && fresh == 0 && old != 0 && s.frames == 1 && s.wrong == 0;
    printf("picture: %s\n", ok ? "ok" : "failed");
    return ok ? 0 : 1;
}
