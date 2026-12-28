/*
 * Moves a running VM's memory into 2 MiB pages: vm-hugepages PID
 *
 * A VM inside this VM gets slow once more than about 10-20 MB of the memory it
 * uses is mapped with 4 KiB pages (see STATUS.md, "Large pages for Android").
 * MADV_COLLAPSE (Linux 6.1) merges them. Only the guest memory of crosvm is
 * touched, and only blocks that have memory but aren't mapped as a large page.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

#ifndef MADV_COLLAPSE
#define MADV_COLLAPSE 25
#endif
#define BLOCK (2ul << 20)
#define PAGES (BLOCK / 4096)
#define PM_PRESENT (1ull << 63)

int main(int argc, char **argv)
{
   if (argc != 2) { fprintf(stderr, "usage: vm-hugepages PID\n"); return 2; }
   int pid = atoi(argv[1]);
   char path[64], line[512];
   snprintf(path, sizeof path, "/proc/%d/maps", pid);
   FILE *maps = fopen(path, "r");
   snprintf(path, sizeof path, "/proc/%d/pagemap", pid);
   int pagemap = open(path, O_RDONLY);
   int pidfd = syscall(SYS_pidfd_open, pid, 0);
   if (!maps || pagemap < 0 || pidfd < 0) { perror("vm-hugepages"); return 1; }

   long small = 0, merged = 0, failed = 0, last = 0;
   struct timespec a, b;
   clock_gettime(CLOCK_MONOTONIC, &a);
   while (fgets(line, sizeof line, maps)) {
      unsigned long start, end;
      if (!strstr(line, "memfd:crosvm_guest") || sscanf(line, "%lx-%lx", &start, &end) != 2) continue;
      for (unsigned long p = (start + BLOCK - 1) & ~(BLOCK - 1); p + BLOCK <= end; p += BLOCK) {
         uint64_t e[PAGES];
         if (pread(pagemap, e, sizeof e, p / 4096 * 8) != sizeof e) continue;
         int present = 0, contiguous = 1;
         for (unsigned i = 0; i < PAGES; i++) {
            present += !!(e[i] & PM_PRESENT);
            contiguous &= (e[i] & ((1ull << 55) - 1)) == (e[0] & ((1ull << 55) - 1)) + i;
         }
         /* An aligned contiguous block may still be mapped page by page. The kernel returns at once if it isn't. */
         if (!present) continue;
         if (!contiguous) small++;
         struct iovec v = { (void *)p, BLOCK };
         if (syscall(SYS_process_madvise, pidfd, &v, 1, MADV_COLLAPSE, 0) == (long)BLOCK) merged += !contiguous;
         else { failed++; last = errno; }
      }
   }
   clock_gettime(CLOCK_MONOTONIC, &b);
   printf("blocks not in a large page: %ld, merged: %ld, failed: %ld%s%s, %.2f s\n", small, merged, failed, failed ? ", last error: " : "",
          failed ? strerror(last) : "", b.tv_sec - a.tv_sec + (b.tv_nsec - a.tv_nsec) / 1e9);
   return failed && !merged;
}
