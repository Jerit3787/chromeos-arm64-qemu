/*
 * How fast does Android's CPU read and write a graphics buffer, compared with ordinary memory? In Android, as shell (adb): buffer-read
 * It prints two reads: the first is slow, because KVM maps the buffer page by page; the second shows whether the buffer is cached.
 * Exit status 0: at the second read, every kind of buffer reads at a quarter of the speed of ordinary memory or better.
 * Build: aarch64-linux-android33-clang -O2 -o buffer-read buffer-read.c -landroid
 */
#include <android/hardware_buffer.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static uint32_t sum;

static double rd(const uint8_t *p, size_t n)   /* ms; bytes one at a time */
{
    double t = now(); uint32_t s = 0;
    for (size_t i = 0; i < n; i += 4) { s += ((const volatile uint8_t *)p)[i]; s += ((const volatile uint8_t *)p)[i + 1]; s += ((const volatile uint8_t *)p)[i + 2]; }
    sum += s; return now() - t;
}

int main(void)
{
    static const struct { const char *n; uint64_t u; } use[] = {
        {"read often", AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN},
        {"read+write often", AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN | AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN},
        {"GPU, read often", AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN | AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT},
        {"GPU, encoder, read often", AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN | AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT | AHARDWAREBUFFER_USAGE_VIDEO_ENCODE},
        {"GPU, encoder", AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT | AHARDWAREBUFFER_USAGE_VIDEO_ENCODE | AHARDWAREBUFFER_USAGE_CPU_READ_RARELY}};
    size_t n = 1920 * 1080 * 4;
    uint8_t *m = malloc(n); memset(m, 3, n);
    double base = 1e9; for (int i = 0; i < 3; i++) { double t = rd(m, n); if (t < base) base = t; }
    int bad = 0;
    printf("ordinary memory: read %.1f ms\n", base);
    for (unsigned k = 0; k < sizeof use / sizeof *use; k++) {
        AHardwareBuffer_Desc d = {.width = 1920, .height = 1080, .layers = 1, .format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM, .usage = use[k].u};
        AHardwareBuffer *b; uint8_t *p;
        double t = now(); if (AHardwareBuffer_allocate(&d, &b)) { printf("%s: not allocated\n", use[k].n); continue; }
        double made = now() - t; t = now();
        if (AHardwareBuffer_lock(b, d.usage & 0xff, -1, 0, (void **)&p)) { printf("%s: no lock\n", use[k].n); bad = 1; continue; }
        double lock = now() - t; t = now(); double r1 = rd(p, n), r = rd(p, n), w = 0;
        if (d.usage & AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN) { t = now(); memset(p, 5, n); w = now() - t; }
        t = now(); AHardwareBuffer_unlock(b, 0); double un = now() - t;

        printf("%s: made %.1f ms, lock %.1f, read %.1f then %.1f, write %.1f, unlock %.1f%s\n", use[k].n, made, lock, r1, r, w, un, r > base * 4 ? "  SLOW" : "");
        bad |= r > base * 4; AHardwareBuffer_release(b);
    }
    fflush(stdout); _exit(bad);   /* the graphics threads are still running */
}
