/* In ChromeOS: buffers from minigbm that are written through their memory only, like Android's permission popups, sampled in OpenGL. And buffers
 * that OpenGL drew to: these must keep what was drawn, whatever is in the memory.
 * Build: zig cc -target aarch64-linux-gnu.2.35 -O2 -I(folder with EGL/ and GLES3/) -o unsent-guest unsent-guest.c -ldl      Run as root. */
#define _GNU_SOURCE
#include "../../guest/mac-video/gl-read.h"
#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
static void *(*cd)(int), *(*bc)(void *, uint32_t, uint32_t, uint32_t, uint32_t); static uint32_t (*bs)(void *); static int (*bfd)(void *); static void (*bd)(void *);
enum { SCANOUT = 1, RENDER = 1 << 2, TEXTURE = 1 << 5, READ = 1 << 9, WRITE = 1 << 11 };   /* minigbm's */
static int bad, ran;
static uint32_t px(uint32_t v, uint32_t x, uint32_t y) { return (v + y * 4099 + x) * 2654435761u; }
static void fill(uint8_t *m, uint32_t st, uint32_t w, uint32_t h, uint32_t v) { for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) ((uint32_t *)(m + y * st))[x] = px(v, x, y); }
static void check(const char *what, const char *k, int swap, uint32_t w, uint32_t h, const uint32_t *g, uint32_t v) {
   uint32_t d = 0; for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) { uint32_t p = px(v, x, y); if (swap) p = (p & 0xff00ff00) | (p >> 16 & 255) | (p & 255) << 16; d += p != g[y * w + x]; }
   ran++; if (d) { bad++; printf("FAIL %s, %s %ux%u: %u pixels wrong\n", what, k, w, h, d); } }
int main(void) {
   gl_init(); void *g = dlopen("libgbm.so.1", RTLD_NOW); cd = dlsym(g, "gbm_create_device"); bc = dlsym(g, "gbm_bo_create"); bs = dlsym(g, "gbm_bo_get_stride"); bfd = dlsym(g, "gbm_bo_get_fd"); bd = dlsym(g, "gbm_bo_destroy"); void *d = cd(open("/dev/dri/renderD128", O_RDWR));
   static const uint32_t S[][2] = {{796, 665}, {721, 1281}, {2560, 1600}, {39, 49}, {2560, 96}}; static const struct { const char *n; uint32_t f, use; } K[] = {{"Android, drawn by the processor", 0x34324241, TEXTURE | READ | WRITE}, {"the same, for the screen", 0x34324241, TEXTURE | SCANOUT | READ | WRITE},
      {"ARGB, for the screen", 0x34325241, TEXTURE | SCANOUT | WRITE}, {"without a processor flag", 0x34324241, TEXTURE | SCANOUT}, {"for drawing", 0x34324241, TEXTURE | SCANOUT | RENDER}, {"for drawing and the processor", 0x34324241, TEXTURE | SCANOUT | RENDER | READ | WRITE}};
   for (int k = 0; k < 6; k++) for (int s = 0; s < 5; s++) { uint32_t w = S[s][0], h = S[s][1], o = 0; int swap = K[k].f == 0x34325241; uint32_t *out = malloc(w * h * 4);
      void *b = bc(d, w, h, K[k].f, K[k].use), *c = bc(d, w, h, K[k].f, K[k].use | RENDER); if (!b || !c) { printf("FAIL no buffer: %s %ux%u\n", K[k].n, w, h); bad++; continue; }
      uint32_t st = bs(b), st2 = bs(c); int fd = bfd(b), fd2 = bfd(c); uint8_t *m = mmap(0, st * h, 3, MAP_SHARED, fd, 0), *m2 = mmap(0, st2 * h, 3, MAP_SHARED, fd2, 0); if (m == MAP_FAILED || m2 == MAP_FAILED) { perror("mmap"); return 2; }
      for (int i = 0; i < 3; i++) { fill(m, st, w, h, i * 1000 + k); gl_read(fd, K[k].f, w, h, 1, &o, &st, (void *)out); check(i ? "written again" : "never sent", K[k].n, swap, w, h, out, i * 1000 + k); }
      /* draw b into c, then put something else into c's memory */
      EGLint a[] = {EGL_WIDTH, w, EGL_HEIGHT, h, EGL_LINUX_DRM_FOURCC_EXT, K[k].f, EGL_DMA_BUF_PLANE0_FD_EXT, fd2, EGL_DMA_BUF_PLANE0_OFFSET_EXT, 0, EGL_DMA_BUF_PLANE0_PITCH_EXT, st2, EGL_NONE}, a1[13]; memcpy(a1, a, sizeof a); a1[7] = fd; a1[11] = st; GLuint t[2], fb;
      EGLImageKHR im = p_eglCreateImageKHR(gl_dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, a), im1 = p_eglCreateImageKHR(gl_dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, a1); g_glGenTextures(2, t); g_glGenFramebuffers(1, &fb);
      for (int i = 0; i < 2; i++) { g_glBindTexture(GL_TEXTURE_2D, t[i]); g_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); g_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST); p_glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, i ? im1 : im); }
      fill(m2, st2, w, h, 5555); fill(m, st, w, h, 7777); g_glBindFramebuffer(GL_FRAMEBUFFER, fb); g_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t[0], 0); g_glUseProgram(gl_prog[0]); g_glViewport(0, 0, w, h); g_glDrawArrays(GL_TRIANGLES, 0, 3);
      for (int i = 0; i < 2; i++) { gl_read(fd2, K[k].f, w, h, 1, &o, &st2, (void *)out); check(i ? "drawn in OpenGL, looked at again" : "drawn in OpenGL", K[k].n, swap, w, h, out, 7777); fill(m2, st2, w, h, 6666); }
      g_glDeleteTextures(2, t); p_eglDestroyImageKHR(gl_dpy, im); p_eglDestroyImageKHR(gl_dpy, im1); munmap(m, st * h); munmap(m2, st2 * h); close(fd); close(fd2); bd(b); bd(c); free(out); }
   printf("%s %d of %d pictures right\n", bad ? "FAIL" : "ok  ", ran - bad, ran); return !!bad; }
