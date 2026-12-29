/* Uploading pictures whose memory comes in pieces, as a VM's memory does: what arrives in the texture must be what was sent, and nothing else
 * may change. Also measures the speed.   upload-pieces [-speed [all|sizes]]    (build and run: upload-pieces.sh) */
#define EGL_EGLEXT_PROTOTYPES
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/uio.h>
#include <time.h>
#include <virglrenderer.h>
struct virgl_box { uint32_t x, y, z, w, h, d; };   /* not in the public header */
#ifndef EGL_PLATFORM_ANGLE_ANGLE
#define EGL_PLATFORM_ANGLE_ANGLE 0x3202
#define EGL_PLATFORM_ANGLE_TYPE_ANGLE 0x3203
#define EGL_PLATFORM_ANGLE_TYPE_METAL_ANGLE 0x3489
#endif
static EGLDisplay dpy; static EGLConfig cfg; static EGLContext first;
static virgl_renderer_gl_context mk(void *c, int s, struct virgl_renderer_gl_ctx_param *p) { (void)c; (void)s; (void)p; EGLint a[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE}; EGLContext x = eglCreateContext(dpy, cfg, p->shared ? eglGetCurrentContext() : first, a); return x; }
static void rm(void *c, virgl_renderer_gl_context x) { (void)c; eglDestroyContext(dpy, x); }
static int cur(void *c, int s, virgl_renderer_gl_context x) { (void)c; (void)s; return eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, x) ? 0 : -1; }
static void fence(void *c, uint32_t f) { (void)c; (void)f; }
static void *egl(void *c) { (void)c; return dpy; }
static struct virgl_renderer_callbacks cb = {.version = 4, .get_egl_display = egl, .write_fence = fence, .create_gl_context = mk, .destroy_gl_context = rm, .make_current = cur};
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static double cpu(void) { struct timespec t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static uint32_t seed = 1; static uint32_t rnd(uint32_t n) { seed = seed * 1664525 + 1013904223; return (uint32_t)(((uint64_t)seed * n) >> 32); }
enum { BGRA = 1, BGRX = 2, RGBA = 67, R8 = 64, R8G8 = 65, RGB565 = 7, RGBA16F = 94, BGRA_SRGB = 100 };
static const struct { int f, size; const char *n; int xmask; } F[] = {{BGRA, 4, "BGRA", 0}, {RGBA, 4, "RGBA", 0}, {BGRX, 4, "BGRX", 1}, {R8, 1, "R8", 0}, {R8G8, 2, "RG8", 0}, {RGBA16F, 8, "RGBA16F", 0}};
/* cut n bytes at p into pieces of about the given size; "scattered" really moves them apart */
static struct iovec *cut(uint8_t *p, size_t n, size_t about, int odd, int *cnt, uint8_t **store) {
   struct iovec *v = calloc(n / (about / 2 + 1) + 3, sizeof *v); size_t o = 0; int k = 0; *store = malloc(n + 64 * (n / (about / 2 + 1) + 3)); uint8_t *q = *store;
   while (o < n) { size_t l = odd ? about / 2 + 1 + rnd((uint32_t)about) : about; if (l > n - o) l = n - o; memcpy(q, p + o, l); v[k++] = (struct iovec){q, l}; q += l + rnd(60); o += l; }
   *cnt = k; return v; }
static int bad, ran, screen;   /* screen: a texture that can go on the screen (a Metal texture here), else an ordinary one */
#define BIND ((1 << 1) | (1 << 3) | (screen ? 1 << 18 | 1 << 20 : 0))
/* have the graphics chip copy texture 7 to 8, so 7 is in use when the next upload comes */
static int use(int w, int h) { uint32_t c[14] = {17 | 13 << 16, 8, 0, 0, 0, 0, 7, 0, 0, 0, 0, (uint32_t)w, (uint32_t)h, 1}; return virgl_renderer_submit_cmd(c, 1, 14); }
static void one(int f, int w, int h, int bx, int by, int bw, int bh, int pad, size_t off, size_t piece, int odd) {
   int s = F[f].size, stride = w * s + pad * s; size_t n = off + (size_t)stride * h; uint8_t *a = malloc(n), *z = malloc((size_t)w * h * s), *back = malloc((size_t)w * h * s), *want = malloc((size_t)w * h * s), *st;
   for (size_t i = 0; i < n; i++) a[i] = rnd(256); for (size_t i = 0; i < (size_t)w * h * s; i++) z[i] = rnd(256);
   if (F[f].f == RGBA16F) { for (size_t i = 0; i + 1 < n - off; i += 2) a[off + i + 1] = 0x30 | (a[off + i + 1] & 0xb); for (size_t i = 0; i < (size_t)w * h * s; i += 2) z[i + 1] = 0x30 | (z[i + 1] & 0xb); }   /* no NaN */
   struct virgl_renderer_resource_create_args c = {.handle = 7, .target = 2, .format = F[f].f, .bind = BIND, .width = w, .height = h, .depth = 1, .array_size = 1};
   struct virgl_box all = {0, 0, 0, w, h, 1}, b = {bx, by, 0, bw, bh, 1}; struct iovec whole = {z, (size_t)w * h * s}, bk = {back, (size_t)w * h * s}; int cnt, e1, e2, e3; struct iovec *v = cut(a, n, piece, odd, &cnt, &st);
   if (virgl_renderer_resource_create(&c, 0, 0)) { printf("FAIL %s %dx%d: can't create\n", F[f].n, w, h); bad++; return; }
   c.handle = 8; virgl_renderer_resource_create(&c, 0, 0); virgl_renderer_ctx_attach_resource(1, 7); virgl_renderer_ctx_attach_resource(1, 8);
   e1 = virgl_renderer_transfer_write_iov(7, 0, 0, w * s, 0, &all, 0, &whole, 1); e1 |= use(w, h);
   e2 = virgl_renderer_transfer_write_iov(7, 0, 0, stride, 0, &b, off, v, cnt); memset(back, 0x5a, (size_t)w * h * s);
   e3 = virgl_renderer_transfer_read_iov(7, 0, 0, w * s, 0, &all, 0, &bk, 1);
   memcpy(want, z, (size_t)w * h * s); for (int y = 0; y < bh; y++) memcpy(want + ((size_t)(by + y) * w + bx) * s, a + off + (size_t)y * stride, (size_t)bw * s);
   uint8_t *copy = malloc((size_t)w * h * s); struct iovec ck = {copy, (size_t)w * h * s}; int e4 = virgl_renderer_transfer_read_iov(8, 0, 0, w * s, 0, &all, 0, &ck, 1); long cd = 0;   /* made before the second upload: must not have it */
   for (size_t i = 0; i < (size_t)w * h * s; i++) if (copy[i] != z[i] && !(F[f].xmask && i % 4 == 3)) cd++; free(copy);
   if (e4 || cd) { bad++; if (bad < 12) printf("FAIL %s %dx%d: the earlier copy has %ld wrong bytes (error %d)\n", F[f].n, w, h, cd, e4); }
   long diff = 0, at = -1; for (size_t i = 0; i < (size_t)w * h * s; i++) if (want[i] != back[i] && !(F[f].xmask && i % 4 == 3)) { if (at < 0) at = i; diff++; }
   ran++; if (e1 || e2 || e3 || diff) { bad++; if (bad < 12) printf("FAIL %s %dx%d part %d,%d %dx%d row +%d offset %zu pieces %d of ~%zu%s: errors %d %d %d, %ld bytes wrong, first at x %ld y %ld\n", F[f].n, w, h, bx, by, bw, bh, pad, off, cnt, piece, odd ? " (odd)" : "", e1, e2, e3, diff, at < 0 ? -1 : at / s % w, at < 0 ? -1 : at / s / w); }
   virgl_renderer_resource_unref(7); virgl_renderer_resource_unref(8); free(a); free(z); free(back); free(want); free(st); free(v); }
/* many pictures of several programs (contexts) in a row, without waiting for the graphics chip: none may show up in another one */
static void overlap(int round) {
   enum { N = 24 }; static const int S[][2] = {{1280, 800}, {300, 200}, {2000, 1500}, {640, 480}, {2560, 1600}}; uint8_t *a[N], *back; int wrong = 0, err = 0;
   for (int i = 0; i < N; i++) { int w = S[(i + round) % 5][0], h = S[(i + round) % 5][1]; size_t n = (size_t)w * h * 4; a[i] = malloc(n); uint32_t v = rnd(~0u); for (size_t k = 0; k < n; k += 4) { uint32_t x = v + (uint32_t)k * 2654435761u; memcpy(a[i] + k, &x, 4); }
      struct virgl_renderer_resource_create_args c = {.handle = 20 + i, .target = 2, .format = RGBA, .bind = BIND, .width = w, .height = h, .depth = 1, .array_size = 1}; err |= virgl_renderer_resource_create(&c, 0, 0); virgl_renderer_ctx_attach_resource(1, 20 + i); virgl_renderer_ctx_attach_resource(2, 20 + i); }
   for (int i = 0; i < N; i++) { int w = S[(i + round) % 5][0], h = S[(i + round) % 5][1], cnt; uint8_t *st; struct virgl_box all = {0, 0, 0, w, h, 1}; struct iovec *v = cut(a[i], (size_t)w * h * 4, 2 << 20, i & 1, &cnt, &st);
      err |= virgl_renderer_transfer_write_iov(20 + i, i % 3, 0, w * 4, 0, &all, 0, v, cnt); memset(st, 0, (size_t)w * h * 4); free(st); free(v); }   /* the VM may reuse its memory at once */
   for (int i = 0; i < N; i++) { int w = S[(i + round) % 5][0], h = S[(i + round) % 5][1]; size_t n = (size_t)w * h * 4; back = malloc(n); struct iovec bk = {back, n}; struct virgl_box all = {0, 0, 0, w, h, 1}; err |= virgl_renderer_transfer_read_iov(20 + i, 0, 0, w * 4, 0, &all, 0, &bk, 1); wrong += !!memcmp(back, a[i], n); free(back); }
   for (int i = 0; i < N; i++) { virgl_renderer_resource_unref(20 + i); free(a[i]); }
   ran += N; bad += wrong + !!err; if (wrong || err) printf("FAIL overlap round %d: %d of %d pictures wrong, error %d\n", round, wrong, N, err); }
static int W = 2560, H = 1600;
static void speed(int f, size_t piece) {
   int w = W, h = H, cnt; size_t n = (size_t)w * h * F[f].size; uint8_t *a = malloc(n), *st; memset(a, 77, n); struct iovec *v = cut(a, n, piece, 0, &cnt, &st); struct virgl_box all = {0, 0, 0, w, h, 1}; double t[60], used = 0;
   struct virgl_renderer_resource_create_args c = {.handle = 7, .target = 2, .format = F[f].f, .bind = BIND, .width = w, .height = h, .depth = 1, .array_size = 1}; virgl_renderer_resource_create(&c, 0, 0); c.handle = 8; virgl_renderer_resource_create(&c, 0, 0); virgl_renderer_ctx_attach_resource(1, 7); virgl_renderer_ctx_attach_resource(1, 8);
   for (int i = 0; i < 60; i++) { double b = now(), k = cpu(); virgl_renderer_transfer_write_iov(7, 0, 0, w * F[f].size, 0, &all, 0, v, cnt); t[i] = now() - b; used += cpu() - k; use(w, h); struct timespec g = {0, 8000000}; nanosleep(&g, 0); }
   for (int i = 0; i < 60; i++) for (int j = i; j; j--) if (t[j] < t[j - 1]) { double x = t[j]; t[j] = t[j - 1]; t[j - 1] = x; }
   printf("speed %s %s %4dx%4d in %5d pieces of %7zu bytes: median %.2f ms, 90%% %.2f ms, processor %.2f ms\n", F[f].n, screen ? "screen  " : "ordinary", w, h, cnt, piece, t[30], t[54], used / 60); virgl_renderer_resource_unref(7); virgl_renderer_resource_unref(8); free(a); free(st); free(v); }
int main(int argc, char **argv) {
   EGLint da[] = {EGL_PLATFORM_ANGLE_TYPE_ANGLE, EGL_PLATFORM_ANGLE_TYPE_METAL_ANGLE, EGL_NONE}, n, ca[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE}, xa[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
   PFNEGLGETPLATFORMDISPLAYEXTPROC g = (void *)eglGetProcAddress("eglGetPlatformDisplayEXT"); dpy = g(EGL_PLATFORM_ANGLE_ANGLE, 0, da); if (!eglInitialize(dpy, 0, 0) || !eglChooseConfig(dpy, ca, &cfg, 1, &n) || !n) { printf("no EGL\n"); return 2; }
   eglBindAPI(EGL_OPENGL_ES_API); first = eglCreateContext(dpy, cfg, 0, xa); eglMakeCurrent(dpy, 0, 0, first); int e = virgl_renderer_init(&dpy, VIRGL_RENDERER_NATIVE_SHARE_TEXTURE, &cb);   /* like QEMU */ if (e) { printf("virgl_renderer_init: %d\n", e); return 2; }
   virgl_renderer_context_create(1, 4, "test"); virgl_renderer_context_create(2, 4, "tes2");
   if (argc > 2 && !strcmp(argv[2], "sizes")) { static const int q[][2] = {{1920, 1080}, {1280, 800}, {640, 400}, {256, 256}, {128, 128}, {64, 64}}; screen = 1; for (int i = 0; i < 6; i++) { W = q[i][0]; H = q[i][1]; speed(1, 2 << 20); } return 0; }
   for (screen = 0; screen < 2; screen++) {
   if (argc > 1) { for (int f = 0; f < 2; f++) { speed(f, 2 << 20); if (argc > 2) { speed(f, 256 << 10); speed(f, 64 << 10); speed(f, 4096); } } continue; }
   for (int f = 0; f < (int)(sizeof F / sizeof *F); f++) {
      int s = F[f].size; size_t pc[] = {1u << 20, 65536, 4096, 5000, 700, 37};
      for (int p = 0; p < 6; p++) for (int odd = 0; odd < 2; odd++) {
         one(f, 640, 400, 0, 0, 640, 400, 0, 0, pc[p], odd);             /* whole picture */
         one(f, 640, 400, 0, 0, 640, 400, 24, 0, pc[p], odd);            /* rows with padding */
         one(f, 640, 400, 33, 21, 301, 177, 0, (size_t)s * 4096, pc[p], odd);   /* a part, starting inside the memory */
         one(f, 640, 400, 600, 399, 40, 1, 7, 0, pc[p], odd);            /* one row, last one */
         one(f, 1, 300, 0, 0, 1, 300, 0, 0, pc[p], odd);                 /* one column */ }
      for (int odd = 0; odd < 2; odd++) { one(f, 1500, 1100, 0, 0, 1500, 1100, 0, 0, 2 << 20, odd); one(f, 1500, 1100, 0, 0, 1500, 1100, 36, 0, 700000, odd); one(f, 1500, 1100, 401, 13, 777, 1000, 3, (size_t)s * 300000, 600001, odd); }   /* large pieces, as in the VM */
      for (int i = 0; i < 60; i++) { int w = 1 + rnd(500), h = 1 + rnd(300), x = rnd(w), y = rnd(h); one(f, w, h, x, y, 1 + rnd(w - x), 1 + rnd(h - y), rnd(9), (size_t)s * rnd(3000), 30 + rnd(rnd(2) ? 200000 : 3000), 1); } } }
   if (argc > 1) return 0;
   for (int i = 0; i < 6; i++) { screen = i & 1; overlap(i); }
   virgl_renderer_reset(); virgl_renderer_context_create(1, 4, "test"); virgl_renderer_context_create(2, 4, "tes2"); overlap(6);   /* the VM restarts */
   virgl_renderer_cleanup(&dpy); eglMakeCurrent(dpy, 0, 0, first); if (virgl_renderer_init(&dpy, VIRGL_RENDERER_NATIVE_SHARE_TEXTURE, &cb)) { printf("FAIL second start\n"); bad++; } else { virgl_renderer_context_create(1, 4, "test"); virgl_renderer_context_create(2, 4, "tes2"); overlap(7); }
   printf("%s %d of %d uploads right\n", bad ? "FAIL" : "ok  ", ran - bad, ran); return !!bad; }
