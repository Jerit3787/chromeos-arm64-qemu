/* R5: map a udmabuf, release the memfd behind it, then unmap. Kernels whose udmabuf maps struct pages log
 * "BUG: Bad page cache ... still mapped when deleted" at the close. Check dmesg afterwards. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <linux/udmabuf.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
int main(void) {
   size_t n = 2 << 20;
   int m = memfd_create("t", MFD_ALLOW_SEALING), u = open("/dev/udmabuf", O_RDWR);
   if (u < 0 || ftruncate(m, n) || fcntl(m, F_ADD_SEALS, F_SEAL_SHRINK)) { perror("setup"); return 1; }
   struct udmabuf_create c = {m, 0, 0, n};
   int d = ioctl(u, UDMABUF_CREATE, &c); if (d < 0) { perror("create"); return 1; }
   volatile char *p = mmap(0, n, PROT_READ | PROT_WRITE, MAP_SHARED, d, 0); if (p == MAP_FAILED) { perror("mmap"); return 1; }
   for (size_t i = 0; i < n; i += 4096) p[i] = 1;
   close(m); usleep(200000); munmap((void *)p, n); close(d); puts("done"); return 0;
}
