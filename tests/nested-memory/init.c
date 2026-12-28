/* Load for a nested VM, like Android's: phases print operations per second or seconds. Runs as init. args on the kernel command line: nbmb=MB nbthr=N nbsec=S */
#define _GNU_SOURCE
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static uint8_t *M; static size_t bytes; static int thr = 8; static double sec = 3, stop_at; static _Atomic long ops; static _Atomic size_t next; static double worst[64]; static int phase;
static _Atomic long bad, checks; static volatile int quit;
/* Every word of 48 MB holds its own address and round; checked and rewritten all the time, so moved or lost memory shows. */
static void *check(void *a) { size_t n = (48 << 20) / 8; volatile uint64_t *v = mmap(0, n * 8, 3, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); for (size_t i = 0; i < n; i++) v[i] = i * 11400714819323198485ull;
   for (uint64_t r = 1; !quit; r++) { for (size_t i = 0; i < n && !quit; i += 64) for (size_t j = i; j < i + 8; j++) { if (v[j] != j * 11400714819323198485ull + (r - 1)) bad++; v[j]++; checks++; } } return 0; }
static uint64_t rnd(uint64_t *s) { *s ^= *s << 13; *s ^= *s >> 7; *s ^= *s << 17; return *s; }
static void *work(void *a) { long id = (long)a, n = 0; uint64_t s = 88172645463325252ull + id * 7919; double w = 0;
   if (phase == 0) { for (size_t o; (o = atomic_fetch_add(&next, 1 << 20)) < bytes;) for (size_t i = 0; i < 1 << 20; i += 4096) M[o + i] = 1; return 0; }
   if (phase == 1) { volatile uint8_t x; while (now() < stop_at) for (int i = 0; i < 50; i++, n++) x = M[rnd(&s) % bytes]; (void)x; }
   if (phase == 2) { /* a 60 Hz animation: every 16.7 ms each thread computes a little and touches 300 pages */ double t = now(); while (t < stop_at) { double b = now(); volatile double z = 1; for (int i = 0; i < 300000; i++) z = z * 1.0000001 + 1; for (int i = 0; i < 300; i++) M[rnd(&s) % bytes]++; double e = now(); if (e - b > w) w = e - b; if (e - b < .0167) n++; t += .0167; double l = t - now(); if (l > 0) usleep(l * 1e6); else t = now(); } worst[id] = w; }
   if (phase == 3) { while (now() < stop_at) { size_t l = 256 << 10; uint8_t *p = mmap(0, l, 3, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); if (p == MAP_FAILED) break; for (size_t i = 0; i < l; i += 4096) p[i] = 1; munmap(p, l); n++; } }
   atomic_fetch_add(&ops, n); return 0; }
static double run(int p) { pthread_t t[64]; phase = p; ops = 0; next = 0; double b = now(); stop_at = b + sec; for (long i = 0; i < thr; i++) pthread_create(&t[i], 0, work, (void *)i); for (int i = 0; i < thr; i++) pthread_join(t[i], 0); return now() - b; }
int main(void) {
   mount("proc", "/proc", "proc", 0, 0); mount("dev", "/dev", "devtmpfs", 0, 0); FILE *f = fopen("/proc/cmdline", "r"); char c[4096] = ""; size_t mb = 1024; if (f) { fgets(c, sizeof c, f); fclose(f); } char *q; if ((q = strstr(c, "nbmb="))) mb = atoi(q + 5); if ((q = strstr(c, "nbthr="))) thr = atoi(q + 6); if ((q = strstr(c, "nbsec="))) sec = atof(q + 6);
   bytes = mb << 20; M = mmap(0, bytes, 3, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); if (M == MAP_FAILED) { printf("NB no memory\n"); goto end; }
   if ((q = strstr(c, "nbline="))) { /* random access, thousands per second, one figure a second */ int secs = atoi(q + 7); run(0); printf("NB line"); sec = 1; for (int i = 0; i < secs; i++) { double t = run(1); printf(" %.0f", ops / t / 1e3); fflush(stdout); } printf("\n"); goto end; }
   long cpus = sysconf(_SC_NPROCESSORS_ONLN); pthread_t ck; pthread_create(&ck, 0, check, 0); double fill = run(0); double t = run(1); double r = ops / t / 1e3; run(2); long good = ops; double w = 0; for (int i = 0; i < thr; i++) if (worst[i] > w) w = worst[i]; long want = thr * sec / .0167; t = run(3); double mm = ops / t;
   double b = now(); for (int i = 0; i < 60; i++) { pid_t p = fork(); if (!p) { for (size_t k = 0; k < 4 << 20; k += 4096) M[k]++; _exit(0); } waitpid(p, 0, 0); } double fk = (now() - b) / 60 * 1e3;
   printf("NB cpus %ld fill %.2f s | random %.1f k/s | frames on time %.0f%% worst %.0f ms | map/unmap %.0f /s | fork %.1f ms | words checked %ld wrong %ld\n", cpus, fill, r, 100. * good / want, w * 1e3, mm, fk, (quit = 1, (long)checks), (long)bad);
end: fflush(stdout); sync(); reboot(RB_POWER_OFF); return 0; }
