/* In ChromeOS: send pictures to the graphics chip the way Android's windows do (memory of the VM -> virtio-gpu -> texture), fetch them back and compare.
 * Build: zig cc -target aarch64-linux-musl -static -O2 -o upload-guest upload-guest.c      Run as root: upload-guest [/dev/dri/renderD128] */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
struct map { uint64_t offset; uint32_t handle, pad; };
struct create { uint32_t target, format, bind, width, height, depth, array_size, last_level, nr_samples, flags, bo_handle, res_handle, size, stride; };
struct box { uint32_t x, y, z, w, h, d; };
struct xfer { uint32_t bo_handle; struct box box; uint32_t level, offset, stride, layer_stride; };
struct wait { uint32_t handle, flags; };
struct init { uint32_t num_params, pad; uint64_t ctx_set_params; }; struct param { uint64_t param, value; };
struct gemclose { uint32_t handle, pad; };
#define MAP _IOWR('d', 0x41, struct map)
#define CREATE _IOWR('d', 0x44, struct create)
#define FROM_HOST _IOWR('d', 0x46, struct xfer)
#define TO_HOST _IOWR('d', 0x47, struct xfer)
#define WAIT _IOWR('d', 0x48, struct wait)
#define INIT _IOWR('d', 0x4b, struct init)
#define CLOSE _IOW('d', 0x09, struct gemclose)
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static void fill(uint32_t *p, int n, uint32_t v) { for (int i = 0; i < n; i++) p[i] = (v + i) * 2654435761u; }
int main(int argc, char **argv) {
   /* the row length has to be 0 for textures like these: the kernel refuses others */
   int fd = open(argc > 1 ? argv[1] : "/dev/dri/renderD128", O_RDWR | O_CLOEXEC); if (fd < 0) { perror("open"); return 2; }
   struct param p = {1, 2}; struct init in = {1, 0, (uintptr_t)&p}; if (ioctl(fd, INIT, &in)) { perror("context"); return 2; }   /* capset 2: virgl */
   static const struct { int w, h; } S[] = {{2560, 1600}, {1920, 1080}, {1280, 800}, {333, 217}}; static const struct { int f; uint32_t bind; const char *n; } K[] = {{1, 0x14000a, "BGRA screen"}, {67, 0x14000a, "RGBA screen"}, {1, 0xa, "BGRA"}, {67, 0xa, "RGBA"}}; int bad = 0, ran = 0;
   for (int k = 0; k < 4; k++) for (int s = 0; s < 4; s++) {
      int w = S[s].w, h = S[s].h, n = w * h; struct create c[3]; uint32_t *m[3]; double t = 0; int r = 0;
      for (int i = 0; i < 3; i++) { c[i] = (struct create){.target = 2, .format = K[k].f, .bind = K[k].bind, .width = w, .height = h, .depth = 1, .array_size = 1, .size = n * 4, .stride = w * 4}; if (ioctl(fd, CREATE, &c[i])) { perror("create"); return 2; }
         struct map a = {0, c[i].bo_handle, 0}; if (ioctl(fd, MAP, &a)) { perror("map"); return 2; } m[i] = mmap(0, n * 4, PROT_READ | PROT_WRITE, MAP_SHARED, fd, a.offset); if (m[i] == MAP_FAILED) { perror("mmap"); return 2; } }
      for (int round = 0; round < 8; round++) {   /* three pictures in turns, sent without waiting in between */
         for (int i = 0; i < 3; i++) fill(m[i], n, round * 1000003u + i * 77777u);
         double b = now(); for (int i = 0; i < 3; i++) { struct xfer x = {c[i].bo_handle, {0, 0, 0, w, h, 1}, 0, 0, 0, 0}; r |= ioctl(fd, TO_HOST, &x); } for (int i = 0; i < 3; i++) { struct wait q = {c[i].bo_handle, 0}; r |= ioctl(fd, WAIT, &q); } t += now() - b;
         struct xfer part = {c[0].bo_handle, {w / 3, h / 4, 0, w / 2, h / 2, 1}, 0, (h / 4 * w + w / 3) * 4, 0, 0}; for (int y = 0; y < h / 2; y++) for (int x = 0; x < w / 2; x++) m[0][(h / 4 + y) * w + w / 3 + x] ^= 0xffffff; r |= ioctl(fd, TO_HOST, &part);   /* a changed part */
         struct wait q = {c[0].bo_handle, 0}; r |= ioctl(fd, WAIT, &q); uint32_t *want = malloc(n * 4);
         for (int i = 0; i < 3; i++) { memcpy(want, m[i], n * 4); memset(m[i], 0, n * 4); struct xfer x = {c[i].bo_handle, {0, 0, 0, w, h, 1}, 0, 0, 0, 0}; r |= ioctl(fd, FROM_HOST, &x); q.handle = c[i].bo_handle; r |= ioctl(fd, WAIT, &q); int d = 0; for (int j = 0; j < n; j++) d += m[i][j] != want[j]; ran++; if (d || r) { bad++; if (bad < 6) printf("FAIL %s %dx%d round %d picture %d: %d pixels wrong, error %d\n", K[k].n, w, h, round, i, d, r); } }
         free(want); }
      printf("%-11s %4dx%-4d %.2f ms per picture\n", K[k].n, w, h, t / 24);
      for (int i = 0; i < 3; i++) { munmap(m[i], n * 4); struct gemclose g = {c[i].bo_handle, 0}; ioctl(fd, CLOSE, &g); } }
   printf("%s %d of %d pictures right\n", bad ? "FAIL" : "ok  ", ran - bad, ran); return !!bad; }
