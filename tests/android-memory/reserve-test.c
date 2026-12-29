/* reserve-test HELPER MB [USE]: does vm-reserve-memory get large pages for a VM, and does the VM keep them? As root in ChromeOS.
 * Breaks up the free memory (not with USE), then lets HELPER reserve a pretended VM of MB megabytes. All of it has to come in large pages.
 * With USE, a program then uses that many megabytes, like ChromeOS after the sign-in; give more than is left, so that the kernel has to swap.
 * It must not take the VM's memory. When the VM ends, the helper has to let go. Exit 0: all right.
 * Without USE it needs MB + 600 of available memory. Another Linux with swap will do too:
 *   systemd-run --pipe -p MemoryMax=900M ./reserve-test ./vm-reserve-memory 512 600
 * Build: zig cc -target aarch64-linux-musl -static -O2 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
static long value(const char *path, const char *key) {
   char l[256]; long v = -1; FILE *f = fopen(path, "r"); while (f && fgets(l, sizeof l, f)) if (!strncmp(l, key, strlen(key))) { v = atol(l + strlen(key)); break; }
   if (f) fclose(f); return v; }
int main(int argc, char **argv) {
   if (argc < 3) return 2;
   long mb = atol(argv[2]), free_mb = value("/proc/meminfo", "MemFree:") >> 10; char pid[16];
   /* Take most of the free memory in 4 KiB pages, then give back 31 of 32: no 2 MiB block stays whole. The rest can be moved. */
   size_t n = (argc > 3 ? 4 : free_mb > 150 ? free_mb - 100 : 50) << 20; char *p = mmap(0, n, 3, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); madvise(p, n, MADV_NOHUGEPAGE); memset(p, 1, n);
   for (size_t i = 0; i < n; i += 128 << 10) madvise(p + i + 4096, (128 << 10) - 4096, MADV_DONTNEED);
   int fd = memfd_create("crosvm_guest", 0); if (fd < 0 || ftruncate(fd, mb << 20)) return 2;
   long small = value("/proc/vmstat", "thp_file_fallback "); struct timespec a, b; snprintf(pid, sizeof pid, "%d", getpid()); clock_gettime(CLOCK_MONOTONIC, &a);
   int out[2]; char line[300] = ""; if (pipe2(out, O_CLOEXEC)) return 2;
   pid_t c = fork(); if (!c) { dup2(out[1], 2); execl(argv[1], argv[1], pid, NULL); _exit(127); }
   close(out[1]); struct pollfd w = {out[0], POLLIN, 0}; int st = poll(&w, 1, 20000) != 1 || read(out[0], line, sizeof line - 1) <= 0; clock_gettime(CLOCK_MONOTONIC, &b); fputs(line, stdout); struct stat s; fstat(fd, &s); small = value("/proc/vmstat", "thp_file_fallback ") - small;
   int ok = !st && s.st_blocks >> 11 == mb && !small;
   printf("%s: %ld of %ld MB, %ld blocks in small pages, %.1f s\n", ok ? "ok" : "FAILED", (long)(s.st_blocks >> 11), mb, small, b.tv_sec - a.tv_sec + (b.tv_nsec - a.tv_nsec) / 1e9);
   if (argc > 3) {
      size_t use = atol(argv[3]) << 20, two = 2 << 20; long out0 = value("/proc/vmstat", "pswpout ");
      munmap(p, n); p = mmap(0, use, 3, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); madvise(p, use, MADV_NOHUGEPAGE); for (size_t i = 0; i < use; i += 4096) { p[i] = i >> 12; p[i + 1] = i >> 20; }
      sleep(1); out0 = value("/proc/vmstat", "pswpout ") - out0; munmap(p, use);
      /* Map the VM's memory here, aligned: what is still in large pages is mapped that way. */
      char *v = mmap(0, (mb << 20) + two, 0, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); v = (char *)(((size_t)v + two - 1) & -two); v = mmap(v, mb << 20, 1, MAP_SHARED | MAP_FIXED, fd, 0);
      long sum = 0; for (long i = 0; i < mb << 20; i += 4096) sum += *(volatile char *)(v + i);
      long large = value("/proc/self/smaps_rollup", "ShmemPmdMapped:") >> 10; munmap(v, mb << 20); int kept = large == mb && !sum; ok &= kept && out0;
      printf("%s: %ld MB swapped, %ld of %ld MB of the VM still in large pages\n", !out0 && kept ? "FAILED (nothing was swapped, use more)" : kept ? "ok" : "FAILED", out0 >> 8, large, mb);
   }
   close(fd); int gone = 0; for (int i = 0; i < 30 && !gone; i++) { gone = waitpid(c, &st, WNOHANG) == c; usleep(100000); }
   if (!gone) { kill(c, SIGKILL); waitpid(c, &st, 0); } ok &= gone && !st; printf("%s: the helper let go\n", gone && !st ? "ok" : "FAILED"); return !ok; }
