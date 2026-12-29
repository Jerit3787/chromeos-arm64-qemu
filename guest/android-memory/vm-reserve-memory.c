/*
 * Reserves all memory of Android's VM, and of a Linux VM with a fixed size, in
 * 2 MiB pages as soon as crosvm starts.
 *
 * Under nested HVF a VM is very slow with 4 KiB pages. Android's memory is
 * allocated as it is used, and after a minute no free 2 MiB blocks are left.
 * So watch for ARCVM's crosvm and allocate its memfd at once, through a mapping
 * that asks for large pages. Pages already in use are kept.
 * The memory is also locked as long as the VM runs. When ChromeOS runs short,
 * the kernel would otherwise split the large pages and swap them out, first
 * those that Android hasn't touched yet.
 *
 * A VM other than Android only counts if it has no balloon (--no-balloon in
 * baguette_dev.conf). With one its size is just an upper limit, which can be
 * most of ChromeOS's memory.
 *
 * vm-reserve-memory: watch for ever    vm-reserve-memory PID: one process, until it ends
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <syslog.h>
#include <unistd.h>

#define STEP (64l << 20)
#define KEEP_FREE_KB (500l << 10) /* leave this to ChromeOS; a VM uses what isn't reserved too, but in slow small pages */

static long value(const char *path, const char *key)
{
   char line[256];
   long v = -1;
   FILE *f = fopen(path, "r");
   while (f && fgets(line, sizeof line, f))
      if (!strncmp(line, key, strlen(key))) { v = atol(line + strlen(key)); break; }
   if (f) fclose(f);
   return v;
}

/* The guest memory of a process, or -1. */
static int guest_memory(int pid)
{
   char path[320], target[64];
   snprintf(path, sizeof path, "/proc/%d/fd", pid);
   DIR *d = opendir(path);
   struct dirent *e;
   int fd = -1;
   while (d && fd < 0 && (e = readdir(d))) {
      snprintf(path, sizeof path, "/proc/%d/fd/%s", pid, e->d_name);
      ssize_t n = readlink(path, target, sizeof target - 1);
      if (n <= 0) continue;
      target[n] = 0;
      if (!strncmp(target, "/memfd:crosvm_guest", 19)) fd = open(path, O_RDWR | O_CLOEXEC);
   }
   if (d) closedir(d);
   return fd;
}

/* crosvm for Android, or for another VM whose memory has a fixed size? */
static int is_ours(int pid)
{
   static char buf[64 << 10]; /* the kernel's parameters come before the options, and they are long */
   char path[64];
   snprintf(path, sizeof path, "/proc/%d/cmdline", pid);
   int fd = open(path, O_RDONLY | O_CLOEXEC);
   if (fd < 0) return 0;
   ssize_t n = 0, k;
   while (n < (ssize_t)sizeof buf && (k = read(fd, buf + n, sizeof buf - n)) > 0) n += k;
   close(fd);
   if (n <= 0 || !memmem(buf, n, "crosvm", 6)) return 0;
   return memmem(buf, n, "ARCVM(", 6) || (memmem(buf, n, "VM(", 3) && memmem(buf, n, "--no-balloon", 13));
}

/* Free memory in whole 2 MiB blocks, in bytes. */
static off_t large_free(void)
{
   char line[512];
   off_t sum = 0;
   FILE *f = fopen("/proc/buddyinfo", "r");
   while (f && fgets(line, sizeof line, f)) {
      int at = 0; /* "Node 0, zone   Normal   1716   1428 ...": free blocks of 4 KiB, 8 KiB, ... */
      if (sscanf(line, "Node %*d, zone %*s%n", &at) < 0 || !at) continue;
      char *s = line + at, *end;
      for (int order = 0;; order++, s = end) {
         long n = strtol(s, &end, 10);
         if (end == s) break;
         if (order >= 9) sum += (off_t)n << (order + 12);
      }
   }
   if (f) fclose(f);
   return sum;
}

static int tell(const char *path, const char *what)
{
   int fd = open(path, O_WRONLY | O_CLOEXEC), ok = fd >= 0 && write(fd, what, strlen(what)) > 0;
   if (fd >= 0) close(fd);
   return ok;
}

/* Asks for large pages and gives them back. Unlike fallocate() or compact_memory, that makes the kernel collect the free pages which
 * the processors keep for themselves. There are thousands, and each one spoils a large block. */
static void collect(void)
{
   char *p = mmap(NULL, STEP, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
   if (p == MAP_FAILED) return;
   if (!madvise(p, STEP, MADV_HUGEPAGE)) for (off_t i = 0; i < STEP; i += 2l << 20) p[i] = 1;
   munmap(p, STEP);
}

/* Lets the kernel move memory together until there is room for one step. Not with pages of 4 KiB instead: the VM would get slow.
 * That only works with enough free memory, and after some hours most of it is file cache. So that goes, but only once for each VM:
 * ChromeOS has to read again what it still needs. */
static int make_room(int *dropped)
{
   for (int i = 0; large_free() < 2 * STEP; i++) {
      if (i < 4) {
         if (i) collect();
         if (tell("/proc/sys/vm/compact_memory", "1")) continue;
      }
      if (large_free() >= STEP + (16l << 20)) return 1;
      if (*dropped || !tell("/proc/sys/vm/drop_caches", "1")) return 0;
      *dropped = 1;
      i = -1;
   }
   return 1;
}

/* How much of our own mapping is in large pages, in bytes. */
static off_t large_mapped(void)
{
   char line[256];
   off_t sum = 0;
   FILE *f = fopen("/proc/self/smaps", "r");
   while (f && fgets(line, sizeof line, f))
      if (!strncmp(line, "ShmemPmdMapped:", 15)) sum += (off_t)atol(line + 15) << 10;
   if (f) fclose(f);
   return sum;
}

/* Returns the locked mapping; it has to stay until the VM ends.
 * The memory comes through the mapping, not from fallocate(): with 7 GB or more ChromeOS sets shmem_enabled to "advise",
 * and then only a mapping with MADV_HUGEPAGE gets large pages. */
static void *reserve(int pid, int fd, off_t size)
{
   const char *why = "all of it";
   off_t p = 0, large = 0;
   int dropped = 0, bad = 0;
   char *map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
   if (map == MAP_FAILED || madvise(map, size, MADV_HUGEPAGE)) why = strerror(errno);
   else while (p < size) {
      if (value("/proc/meminfo", "MemAvailable:") - (STEP >> 10) < KEEP_FREE_KB) { why = "stopped, the rest is for ChromeOS"; break; }
      if (!make_room(&dropped)) { why = "stopped, no more large pages"; break; }
      off_t n = size - p < STEP ? size - p : STEP, before = large;
      if (mlock(map + p, n)) { why = strerror(errno); break; }
      p += n;
      large = large_mapped();
      if (large - before >= n / 2) { bad = 0; continue; }
      /* Much of this step came in small pages. It can't be taken back, the VM may use it already. Clean up for the rest, but only once. */
      if (bad++) { why = "stopped, got small pages"; break; }
      if (!dropped) dropped = tell("/proc/sys/vm/drop_caches", "1");
      collect();
      tell("/proc/sys/vm/compact_memory", "1");
   }
   syslog(LOG_INFO, "pid %d: reserved %ld of %ld MB, %ld MB in large pages: %s", pid, (long)(p >> 20), (long)(size >> 20), (long)(large >> 20), why);
   return map;
}

/* The guest memory of a process if it is the one with this inode (or any, for 0), or -1. */
static int open_memory(int pid, ino_t inode, struct stat *s)
{
   int fd = guest_memory(pid);
   if (fd >= 0 && (fstat(fd, s) || !s->st_size || (inode && s->st_ino != inode))) { close(fd); fd = -1; }
   return fd;
}

static void hold(int pid, int fd, struct stat *s)
{
   ino_t inode = s->st_ino;
   off_t size = s->st_size;
   int end = syscall(SYS_pidfd_open, pid, 0); /* readable when the process ends */
   void *map = reserve(pid, fd, size);
   close(fd);
   if (end >= 0) { struct pollfd w = {end, POLLIN, 0}; while (poll(&w, 1, -1) < 0 && errno == EINTR) {} close(end); }
   while ((fd = open_memory(pid, inode, s)) >= 0) { close(fd); usleep(300000); }
   if (map != MAP_FAILED) munmap(map, size); /* or the memory of a VM that has ended would never be free again */
}

int main(int argc, char **argv)
{
   struct stat s;
   int fd = open("/proc/self/oom_score_adj", O_WRONLY | O_CLOEXEC); /* Android's memory isn't ours to be killed for */
   if (fd >= 0) { if (write(fd, "-1000", 5) < 0) perror("oom_score_adj"); close(fd); }
   openlog("vm-reserve-memory", argc > 1 ? LOG_PERROR : 0, LOG_DAEMON);
   if (argc > 1) {
      if ((fd = open_memory(atoi(argv[1]), 0, &s)) < 0) { fprintf(stderr, "no guest memory\n"); return 1; }
      hold(atoi(argv[1]), fd, &s);
      return 0;
   }
   /* Looking at a process costs time, and ChromeOS has hundreds. One that hasn't been a VM for 6 seconds won't become one. */
   static struct { int pid; int looks; } seen[1 << 16];
   struct { pid_t child; ino_t inode; } vm[8] = {{0}}; /* one child for each VM, as long as it runs */
   for (;; usleep(300000)) {
      for (int i = 0; i < 8; i++)
         if (vm[i].child && waitpid(vm[i].child, NULL, WNOHANG)) { vm[i].child = 0; memset(seen, 0, sizeof seen); }
      DIR *d = opendir("/proc");
      struct dirent *e;
      while (d && (e = readdir(d))) {
         int pid = atoi(e->d_name), room = -1;
         if (pid <= 0) continue;
         int at = pid % (1 << 16);
         if (seen[at].pid != pid) { seen[at].pid = pid; seen[at].looks = 0; }
         if (seen[at].looks >= 20) continue;
         seen[at].looks++;
         if (!is_ours(pid) || (fd = open_memory(pid, 0, &s)) < 0) continue;
         for (int i = 0; i < 8; i++) {
            if (!vm[i].child) { if (room < 0) room = i; }
            else if (vm[i].inode == s.st_ino) { room = -1; break; } /* crosvm has several processes with the same memory */
         }
         pid_t parent = getpid(), child = room >= 0 ? fork() : -1;
         if (!child) {
            prctl(PR_SET_PDEATHSIG, SIGTERM);
            if (getppid() == parent) hold(pid, fd, &s);
            _exit(0);
         }
         if (child > 0) { vm[room].child = child; vm[room].inode = s.st_ino; }
         close(fd);
      }
      if (d) closedir(d);
   }
}
