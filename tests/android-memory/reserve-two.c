/* reserve-two HELPER [MB [FILE]]: vm-reserve-memory with several VMs at once, as root in ChromeOS or another Linux with shmem_enabled=always.
 * Pretends to be crosvm three times: Android, Linux with a fixed size (--no-balloon), and Linux as ChromeOS starts it. The first two have to be
 * reserved while both run, the third left alone: its size is only an upper limit. Memory has to come back when a VM ends, and the next one be reserved.
 * With FILE, first fills the free memory with cached pages of that (new, empty) file in random order, like ChromeOS after some hours: the cache has to
 * make room, since moving pages together only helps if enough memory is free.
 * Needs 4 x MB (64) + 600 MB of available memory. Stop the installed helper first. Build: zig cc -target aarch64-linux-musl -static -O2 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
static long mb = 64; static int bad;
static pid_t vm(int fd, const char *tag, const char *opt) { pid_t p = fork(); if (!p) { char pad[600]; memset(pad, 'x', 599); pad[599] = 0; dup2(fd, 50); execl("/proc/self/exe", "/usr/bin/crosvm", "--syslog-tag", tag, "run", "--params", pad, opt, NULL); _exit(1); } return p; }
static int mem(void) { int fd = memfd_create("crosvm_guest", MFD_CLOEXEC); if (fd < 0 || ftruncate(fd, mb << 20)) exit(2); return fd; }
static long has(int fd) { struct stat s; fstat(fd, &s); return s.st_blocks >> 11; }
static long shmem(void) { char l[200]; long v = 0; FILE *f = fopen("/proc/meminfo", "r"); while (fgets(l, 200, f)) sscanf(l, "Shmem: %ld", &v); fclose(f); return v >> 10; }
static long info(const char *k) { char l[200]; long v = 0; FILE *f = fopen("/proc/meminfo", "r"); while (fgets(l, 200, f)) if (!strncmp(l, k, strlen(k))) v = atol(l + strlen(k)); fclose(f); return v >> 10; }
static void fill(const char *file) { int fd = open(file, O_RDWR | O_CREAT | O_EXCL, 0600); long n = 1 << 21; char b[4096]; if (fd < 0 || ftruncate(fd, n * 4096)) { perror(file); exit(2); } unlink(file); posix_fadvise(fd, 0, 0, POSIX_FADV_RANDOM);
   for (long i = 0; i < n && (i % 1000 || info("MemFree:") > 150); i++) if (pread(fd, b, 4096, (i * 611953 % n) * 4096) < 0) exit(2); printf("filled with cache: %ld MB free, %ld MB available\n", info("MemFree:"), info("MemAvailable:")); /* fd stays open */ }
static void want(const char *n, int ok, long v) { printf("%s %s (%ld MB)\n", ok ? "ok  " : "FAIL", n, v); bad += !ok; }
static long used(pid_t h) { char p[64], l[600]; long s = 0, u, k; int pid, pp; FILE *f = popen("cat /proc/[0-9]*/stat 2>/dev/null", "r"); while (fgets(l, 600, f)) { char *e = strrchr(l, ')'); if (e && sscanf(l, "%d", &pid) == 1 && sscanf(e + 1, " %*c %d %*d %*d %*d %*d %*u %*u %*u %*u %*u %ld %ld", &pp, &u, &k) == 3 && (pid == h || pp == h)) s += u + k; } pclose(f); return s; }
static void until(int fd) { for (int i = 0; i < 40 && has(fd) < mb; i++) usleep(100000); }
int main(int c, char **v) { if (strstr(v[0], "crosvm")) { pause(); return 0; } if (c < 2) return 2; if (c > 2) mb = atol(v[2]); setvbuf(stdout, 0, _IOLBF, 0);
   if (c > 3) fill(v[3]); long base = shmem(), large = info("ShmemHugePages:"); pid_t h = fork(); if (!h) { execl(v[1], v[1], NULL); _exit(1); }
   int a = mem(), l = mem(), n = mem(); pid_t pa = vm(a, "ARCVM(32)", "--no-balloon"); until(a); want("Android is reserved", has(a) == mb, has(a));
   pid_t pn = vm(n, "VM(34)", "--mem"), pl = vm(l, "VM(33)", "--no-balloon"); until(l); want("Linux with a fixed size is reserved while Android runs", has(l) == mb, has(l)); usleep(700000); large = info("ShmemHugePages:") - large; want("all but a little of that is in large pages", large >= 2 * mb * 9 / 10, large); want("Linux with a balloon is left alone", has(n) == 0, has(n));
   long all = shmem(); kill(pl, 9); waitpid(pl, 0, 0); close(l); for (int i = 0; i < 20 && shmem() > all - mb + 2; i++) usleep(100000); want("the memory of an ended VM comes back", shmem() <= all - mb + 2, all - shmem()); want("Android keeps its memory", has(a) == mb, has(a));
   l = mem(); pl = vm(l, "VM(35)", "--no-balloon"); until(l); want("Linux is reserved again at its next start", has(l) == mb, has(l));
   sleep(8); long t = used(h); sleep(5); t = used(h) - t; printf("%s while the VMs run, the helper uses at most 0.5%% of a processor (%ld ms in 5 s)\n", t <= 2 ? "ok  " : "FAIL", t * 10); bad += t > 2;
   int z = 0; char b[99]; kill(pa, 9); waitpid(pa, 0, 0); close(a); a = mem(); pa = vm(a, "ARCVM(36)", "--no-balloon"); until(a); want("Android is reserved again at its next start", has(a) == mb, has(a)); usleep(500000);
   snprintf(b, 99, "ps -o stat= --ppid %d 2>/dev/null | grep -c Z", h); FILE *f = popen(b, "r"); if (f && fscanf(f, "%d", &z) != 1) z = 0; want("no dead helpers left", !z, z);
   kill(pa, 9); kill(pl, 9); kill(pn, 9); kill(h, 15); usleep(300000); int s; want("the helper ends when told to", waitpid(h, &s, WNOHANG) == h, 0); for (int i = 0; i < 15 && shmem() > base + 4; i++) usleep(100000);
   close(a); close(l); close(n); usleep(500000); want("nothing is kept afterwards", shmem() <= base + 4, shmem() - base); printf("%s\n", bad ? "FAILED" : "ALL OK"); return bad; }
