/* Which buffers does minigbm refuse? Tries the formats, sizes and uses that crosvm asks for on behalf of Android.
 * usage: bo-matrix [libgbm.so]    prints one line per refused format and use, with the sizes */
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
int main(int c, char **v) {
   void *g = dlopen(c > 1 ? v[1] : "libgbm.so.1", RTLD_NOW); if (!g) { puts(dlerror()); return 1; }
   void *(*cd)(int) = dlsym(g, "gbm_create_device"), *(*bc)(void *, uint32_t, uint32_t, uint32_t, uint32_t) = dlsym(g, "gbm_bo_create"); void (*bd)(void *) = dlsym(g, "gbm_bo_destroy");
   int drm = open("/dev/dri/renderD128", O_RDWR); void *d = cd(drm); if (!d) { puts("no device"); return 1; }
   static const char *fmt[] = {"YV12", "9997", "NV12", "RG16", "AB24", "XB24", "R8  "};
   static const struct { const char *n; uint32_t f; } use[] = {{"texture", 1 << 5}, {"render", 1 << 2}, {"scanout", 1}, {"linear", 1 << 4}, {"sw-read", 1 << 9}, {"sw-write", 1 << 11}, {"decoder", 1 << 13}};
   static const uint32_t size[][2] = {{576, 1024}, {720, 1280}, {360, 640}, {540, 960}, {576, 1022}, {1080, 1920}, {270, 480}, {404, 720}, {406, 720}, {1024, 576}};
   int bad = 0, all = 0;
   for (int f = 0; f < 7; f++) for (uint32_t m = 1; m < 128; m++) {
      uint32_t x, u = 0; memcpy(&x, fmt[f], 4); char sizes[256] = "", *e = sizes; int n = 0, err = 0; for (int i = 0; i < 7; i++) if (m >> i & 1) u |= use[i].f;
      for (int s = 0; s < 10; s++) { errno = 0; void *b = bc(d, size[s][0], size[s][1], x, u); all++; if (b) bd(b); else { err = errno; n++; e += sprintf(e, " %ux%u", size[s][0], size[s][1]); } }
      if (!n) continue;
      bad += n; printf("%s", fmt[f]); for (int i = 0; i < 7; i++) if (m >> i & 1) printf(" %s", use[i].n); printf(": %s,%s\n", strerror(err), n == 10 ? " every size" : sizes);
   }
   printf("%d of %d refused\n", bad, all); return 0;
}
