/* Sample NV12 and YV12 buffers from minigbm in OpenGL, in sizes that need rounding, after whole and partial updates. */
#define _GNU_SOURCE
#include "gl-read.h"
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
struct xfer { uint32_t bo, x, y, z, w, h, d, level, offset, stride, layer_stride; }; struct prime { uint32_t handle, flags; int32_t fd; };
int main(void) {
   gl_init(); void *g = dlopen("libgbm.so.1", RTLD_NOW); int drm = open("/dev/dri/renderD128", O_RDWR), bad = 0;
   void *(*cd)(int) = dlsym(g, "gbm_create_device"), *(*bc)(void *, uint32_t, uint32_t, uint32_t, uint32_t) = dlsym(g, "gbm_bo_create"); uint32_t (*st)(void *, int) = dlsym(g, "gbm_bo_get_stride_for_plane"), (*of)(void *, int) = dlsym(g, "gbm_bo_get_offset"); int (*bfd)(void *) = dlsym(g, "gbm_bo_get_fd");
   void *d = cd(drm); static const uint32_t size[][2] = {{640, 368}, {854, 480}, {1920, 1080}, {176, 144}, {322, 242}};
   for (int k = 0; k < 5; k++) /* 2: YV12 the way Android asks for it, 3: plain, 4: NV12 for a video in its own window */ for (int s = 0; s < 5; s++) for (int part = 0; part < 3; part++) { /* 2: like Chrome, which writes through mmap and doesn't tell the host */
      int f = k % 4; uint32_t w = size[s][0], h = size[s][1], o[3], t[3]; int n = f ? 3 : 2; void *b = bc(d, w, h, f >= 2 ? 0x32315659 : f ? 0x37393939 : 0x3231564e, f == 2 ? 1 << 5 | 1 << 4 | 1 << 11 : 1 << 5 | 1 << 13 | 1 << 9 | 1 << 11 | k / 4); if (!b) { printf("no buffer %d %ux%u\n", f, w, h); bad++; continue; }
      for (int i = 0; i < n; i++) o[i] = of(b, i), t[i] = st(b, i); int fd = bfd(b); size_t len = lseek(fd, 0, SEEK_END); uint8_t *m = mmap(0, len, 3, MAP_SHARED, fd, 0); struct prime p = {.fd = fd}; ioctl(drm, _IOWR('d', 0x2e, struct prime), &p);
      for (int pass = 0; pass <= (part == 1); pass++) {
         uint32_t x0 = pass ? w / 4 & ~1 : 0, y0 = pass ? h / 4 & ~1 : 0, x1 = pass ? w / 2 & ~1 : w, y1 = pass ? h / 2 & ~1 : h;
         for (uint32_t y = y0; y < y1; y++) for (uint32_t x = x0; x < x1; x++) m[o[0] + y * t[0] + x] = 40 + (x / 4 * 3 + y / 4 * 5 + pass * 90) % 180;
         for (uint32_t y = y0 / 2; y < (y1 + 1) / 2; y++) for (uint32_t x = x0 / 2; x < (x1 + 1) / 2; x++) { uint8_t a = 90 + x * 60 / w + pass * 30, c = 100 + y * 80 / h - pass * 30; if (f) m[o[2] + y * t[2] + x] = a, m[o[1] + y * t[1] + x] = c; else m[o[1] + y * t[1] + 2 * x] = a, m[o[1] + y * t[1] + 2 * x + 1] = c; }
         struct xfer q = {.bo = p.handle, .x = x0, .y = y0, .w = x1 - x0, .h = y1 - y0, .d = 1}; if (part < 2 && ioctl(drm, _IOWR('d', 0x47, struct xfer), &q)) perror("transfer");
      }
      uint8_t *rgb = malloc(w * h * 4); gl_read(fd, f ? 0x32315659 : 0x3231564e, w, h, n, o, t, rgb);
      double e = gl_rgb_error(rgb, w, h, m + o[0], t[0], f ? m + o[2] : m + o[1], f ? m + o[1] : m + o[1] + 1, t[1], f ? 1 : 2);
      printf("%s %s %ux%u%s, stride %u %u: average error %.2f\n", e < 2 ? "ok  " : "FAIL", f == 3 ? "YVU420" : f == 2 ? "YV12 + linear" : f ? "YV12" : k ? "NV12 + scanout" : "NV12", w, h, part == 2 ? ", no transfer" : part ? ", part changed" : "", t[0], t[1], e); bad += e >= 2; free(rgb); munmap(m, len); close(fd);
   }
   return bad;
}
