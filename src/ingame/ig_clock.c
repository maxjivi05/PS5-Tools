#include "ig_core.h"

uint64_t ig_now_us(uint64_t tsc_hz)
{
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    uint64_t t = (uint64_t)hi << 32 | lo;
    return tsc_hz ? t / tsc_hz * 1000000u + t % tsc_hz * 1000000u / tsc_hz : 0;
}
