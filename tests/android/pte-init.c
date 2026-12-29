/*
 * The only program (/init) of a small VM with Android's kernel: how long does it take to map memory?
 *  "ahead": first touch of a shared file whose pages are all there; the kernel maps 16 pages at a time (do_set_pte)
 *  "copy":  writes to a private mapping of it (wp_page_copy)
 * It also checks the contents, and prints "time NAME: N ns a page".
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <fcntl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>

#define PAGES 4096
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e9 + t.tv_nsec; }
static void end(const char *s) { printf("%s\n", s); fflush(stdout); tcdrain(1); sync(); reboot(RB_AUTOBOOT); for (;;) pause(); }

int main(void)
{
    int fd, bad = 0;
    char *p;

    mkdir("/dev", 0755); mount("dev", "/dev", "devtmpfs", 0, 0);
    if ((fd = open("/dev/console", O_RDWR)) >= 0) { dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); }
    mkdir("/t", 0755);
    if (mount("tmpfs", "/t", "tmpfs", 0, "huge=never")) end("FAIL tmpfs");
    fd = open("/t/f", O_RDWR | O_CREAT, 0600);
    for (uint32_t i = 0; i < PAGES; i++) { uint32_t b[1024]; for (int j = 0; j < 1024; j++) b[j] = i * 1024 + j; if (write(fd, b, 4096) != 4096) end("FAIL write"); }
    for (int round = 0; round < 3; round++) {
        double t = now();
        p = mmap(0, PAGES * 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        for (uint32_t i = 0; i < PAGES; i++) bad += ((volatile uint32_t *)(p + i * 4096))[5] != i * 1024 + 5;
        printf("time ahead: %.0f ns a page\n", (now() - t) / PAGES); munmap(p, PAGES * 4096);
        p = mmap(0, PAGES * 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
        for (uint32_t i = 0; i < PAGES; i++) bad += ((volatile uint32_t *)(p + i * 4096))[7] != i * 1024 + 7;
        t = now();
        for (uint32_t i = 0; i < PAGES; i++) ((volatile uint32_t *)(p + i * 4096))[9] = ~i;
        printf("time copy: %.0f ns a page\n", (now() - t) / PAGES);
        for (uint32_t i = 0; i < PAGES; i++) bad += ((volatile uint32_t *)(p + i * 4096))[9] != ~i || ((volatile uint32_t *)(p + i * 4096))[1023] != i * 1024 + 1023;
        munmap(p, PAGES * 4096);
    }
    p = mmap(0, PAGES * 4096, PROT_READ, MAP_SHARED, fd, 0);
    for (uint32_t i = 0; i < PAGES; i++) bad += ((volatile uint32_t *)(p + i * 4096))[9] != i * 1024 + 9;
    end(bad ? "FAIL contents" : "DONE");
}
