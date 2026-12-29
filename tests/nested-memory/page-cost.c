/* What does a page cost in a VM, by how the host holds it?      zig cc -target aarch64-linux-musl -static -O2 -o page-cost page-cost.c
 * page-cost touch MB   in the VM, as root: "guest page number, ns for the first touch, ns for later random reads" of each page of new memory
 * page-cost sum MB     the same, but only a summary
 * page-cost map PID    in the host, as root: every 2 MiB of crosvm's guest memory: H = one large page, s = small pages, . = nothing there */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
static uint64_t ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000ull + t.tv_nsec; }
int main(int c, char **v) { char b[300]; if (c < 3) return 2;
   if (!strcmp(v[1], "touch")) { long n = atol(v[2]) * 256; volatile char *p = mmap(0, n * 4096, 3, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); madvise((void *)p, n * 4096, MADV_NOHUGEPAGE); uint64_t *a = calloc(n, 8), *r = calloc(n, 8), e, s0 = ns(); long done = 0; memset(a, 0, n * 8); memset(r, 0, n * 8);
      for (; done < n && ns() - s0 < 4000000000ull; done++) { uint64_t t = ns(); p[done * 4096] = 1; a[done] = ns() - t; } uint32_t x = 1; s0 = ns(); long k = 0; static uint32_t cnt[1 << 20];
      for (; k < 4 * done && ns() - s0 < 3000000000ull; k++) { x = x * 1664525u + 1013904223u; long i = (x >> 4) % done; uint64_t t = ns(); (void)p[i * 4096 + (x >> 24) * 8]; r[i] += ns() - t; cnt[i]++; }
      int f = open("/proc/self/pagemap", O_RDONLY); for (long i = 0; i < done; i++) { e = 0; pread(f, &e, 8, ((uintptr_t)p / 4096 + i) * 8); printf("%llx %llu %llu\n", (unsigned long long)(e & ((1ull << 55) - 1)), (unsigned long long)a[i], cnt[i] ? (unsigned long long)(r[i] / cnt[i]) : 0ull); } return 0; }
   if (!strcmp(v[1], "sum")) { long n = atol(v[2]) * 256, k = 0, slow = 0; volatile char *p = mmap(0, n * 4096, 3, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); madvise((void *)p, n * 4096, MADV_NOHUGEPAGE); static uint32_t h[100001]; uint64_t s0 = ns(), t, d;
      for (; k < n && ns() - s0 < 5000000000ull; k++) { t = ns(); p[k * 4096] = 1; d = (ns() - t) / 100; h[d > 100000 ? 100000 : d]++; slow += d > 1000; } d = ns() - s0; long c = 0, i = 0; while (i < 100000 && (c += h[i]) < k / 2) i++;
      printf("%ld of %ld new pages in %.2f s: %.1f us each, median %.1f us, %.1f%% over 100 us\n", k, n, d / 1e9, d / 1e3 / k, i / 10.0, 100.0 * slow / k); return 0; }
   sprintf(b, "/proc/%s/maps", v[2]); FILE *m = fopen(b, "r"); unsigned long lo = 0, hi = 0; while (fgets(b, 300, m)) if (strstr(b, "crosvm_guest")) { sscanf(b, "%lx-%lx", &lo, &hi); break; }
   sprintf(b, "/proc/%s/pagemap", v[2]); int f = open(b, O_RDONLY), g = open("/proc/kpageflags", O_RDONLY); static uint64_t q[512];
   for (unsigned long a = lo; a < hi; a += 2 << 20) { memset(q, 0, sizeof q); pread(f, q, sizeof q, a / 4096 * 8); int here = 0, in = 1; uint64_t p0 = q[0] & ((1ull << 55) - 1), fl = 0; for (int i = 0; i < 512; i++) { here += q[i] >> 63; in &= (q[i] >> 63) && (q[i] & ((1ull << 55) - 1)) == p0 + i; } pread(g, &fl, 8, p0 * 8); putchar(!here ? '.' : in && !(p0 & 511) && (fl >> 22 & 1) ? 'H' : 's'); } puts(""); return 0; }
