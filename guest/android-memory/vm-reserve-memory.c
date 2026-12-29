/*
 * Reserves all memory of Android's VM in 2 MiB pages as soon as crosvm starts.
 *
 * Under nested HVF a VM is very slow with 4 KiB pages. Android's memory is
 * allocated as it is used, and after a minute no free 2 MiB blocks are left.
 * So watch for ARCVM's crosvm and allocate its memfd at once; the kernel uses
 * large pages for it (shmem_enabled=always). Pages already in use are kept.
 * The memory is also locked as long as the VM runs. When ChromeOS runs short,
 * the kernel would otherwise split the large pages and swap them out, first
 * those that Android hasn't touched yet.
 *
 * vm-reserve-memory: watch for ever    vm-reserve-memory PID: one process, until it ends
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <syslog.h>
#include <unistd.h>

#define STEP (64l << 20)
#define KEEP_FREE_KB (500l << 10) /* leave this to ChromeOS; Android uses what isn't reserved too, but in slow small pages */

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

static int is_arcvm(int pid)
{
   char path[64], buf[512];
   snprintf(path, sizeof path, "/proc/%d/cmdline", pid);
   int fd = open(path, O_RDONLY | O_CLOEXEC);
   if (fd < 0) return 0;
   ssize_t n = read(fd, buf, sizeof buf);
   close(fd);
   return n > 0 && memmem(buf, n, "crosvm", 6) && memmem(buf, n, "ARCVM(", 6);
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

/* Lets the kernel move memory together until there is room for one step. Not with pages of 4 KiB instead: Android would get slow. */
static int make_room(void)
{
   for (int i = 0; large_free() < 2 * STEP; i++) {
      int fd = i < 3 ? open("/proc/sys/vm/compact_memory", O_WRONLY | O_CLOEXEC) : -1;
      if (fd < 0) return large_free() >= STEP + (16l << 20);
      if (write(fd, "1", 1) < 0) i = 3;
      close(fd);
   }
   return 1;
}

/* Returns the locked mapping; it has to stay until the VM ends. */
static void *reserve(int pid, int fd, off_t size)
{
   long small = value("/proc/vmstat", "thp_file_fallback ");
   const char *why = "all of it";
   off_t p = 0;
   char *map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
   int locked = map != MAP_FAILED;
   for (; p < size; p += STEP) {
      if (value("/proc/meminfo", "MemAvailable:") - (STEP >> 10) < KEEP_FREE_KB) { why = "stopped, the rest is for ChromeOS"; break; }
      if (!make_room()) { why = "stopped, no more large pages"; break; }
      off_t n = size - p < STEP ? size - p : STEP;
      if (fallocate(fd, 0, p, n)) { why = strerror(errno); break; }
      if (locked && mlock(map + p, n)) locked = 0;
      if (value("/proc/vmstat", "thp_file_fallback ") != small) { p += STEP; why = "stopped, got small pages"; break; }
   }
   syslog(LOG_INFO, "pid %d: reserved %ld of %ld MB: %s%s", pid, (long)((p < size ? p : size) >> 20), (long)(size >> 20), why, locked ? "" : "; NOT LOCKED");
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
   void *map = reserve(pid, fd, size);
   close(fd);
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
   for (;; usleep(300000)) {
      DIR *d = opendir("/proc");
      struct dirent *e;
      while (d && (e = readdir(d))) {
         int pid = atoi(e->d_name);
         if (pid > 0 && is_arcvm(pid) && (fd = open_memory(pid, 0, &s)) >= 0) hold(pid, fd, &s);
      }
      if (d) closedir(d);
   }
}
