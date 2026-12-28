/*
 * Reserves all memory of Android's VM in 2 MiB pages as soon as crosvm starts.
 *
 * Under nested HVF a VM is very slow with 4 KiB pages. Android's memory is
 * allocated as it is used, and after a minute no free 2 MiB blocks are left.
 * So watch for ARCVM's crosvm and allocate its memfd at once; the kernel uses
 * large pages for it (shmem_enabled=always). Pages already in use are kept.
 *
 * vm-reserve-memory: watch for ever    vm-reserve-memory PID: do one process
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <syslog.h>
#include <unistd.h>

#define STEP (64l << 20)
#define KEEP_FREE_KB (900l << 10) /* leave this to ChromeOS */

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

static void reserve(int pid, int fd, off_t size)
{
   long small = value("/proc/vmstat", "thp_file_fallback ");
   const char *why = "all of it";
   off_t p = 0;
   for (; p < size; p += STEP) {
      if (value("/proc/meminfo", "MemAvailable:") - (STEP >> 10) < KEEP_FREE_KB) { why = "stopped, the rest is for ChromeOS"; break; }
      if (fallocate(fd, 0, p, size - p < STEP ? size - p : STEP)) { why = strerror(errno); break; }
      if (value("/proc/vmstat", "thp_file_fallback ") != small) { p += STEP; why = "stopped, no more large pages"; break; }
   }
   syslog(LOG_INFO, "pid %d: reserved %ld of %ld MB: %s", pid, (long)((p < size ? p : size) >> 20), (long)(size >> 20), why);
}

int main(int argc, char **argv)
{
   ino_t last = 0;
   openlog("vm-reserve-memory", argc > 1 ? LOG_PERROR : 0, LOG_DAEMON);
   for (;; usleep(300000)) {
      DIR *d = opendir("/proc");
      struct dirent *e;
      while (d && (e = readdir(d))) {
         int pid = atoi(e->d_name);
         if (pid <= 0 || (argc > 1 ? pid != atoi(argv[1]) : !is_arcvm(pid))) continue;
         struct stat s;
         int fd = guest_memory(pid);
         if (fd < 0) { if (argc > 1) { perror("guest memory"); return 1; } continue; }
         if (!fstat(fd, &s) && s.st_size && s.st_ino != last) { last = s.st_ino; reserve(pid, fd, s.st_size); }
         close(fd);
         if (argc > 1) return 0;
      }
      if (d) closedir(d);
   }
}
