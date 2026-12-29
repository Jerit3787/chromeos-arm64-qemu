/* Pictures that a program in the VM wrote into shared memory without sending them (Android's permission popups): the host has to fetch them
 * before it reads them, and must not overwrite what the graphics chip drew.      (build and run: TEST=unsent upload-pieces.sh) */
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
#include <virgl_protocol.h>
#include <virgl_hw.h>
#define PLATFORM_ANGLE 0x3202
static EGLDisplay dpy; static EGLConfig cfg; static EGLContext first;
static virgl_renderer_gl_context mk(void *c, int s, struct virgl_renderer_gl_ctx_param *p) { (void)c; (void)s; EGLint a[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE}; return eglCreateContext(dpy, cfg, p->shared ? eglGetCurrentContext() : first, a); }
static void rm(void *c, virgl_renderer_gl_context x) { (void)c; eglDestroyContext(dpy, x); }
static int cur(void *c, int s, virgl_renderer_gl_context x) { (void)c; (void)s; return eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, x) ? 0 : -1; }
static void fence(void *c, uint32_t f) { (void)c; (void)f; }
static void *egl(void *c) { (void)c; return dpy; }
static struct virgl_renderer_callbacks cb = {.version = 4, .get_egl_display = egl, .write_fence = fence, .create_gl_context = mk, .destroy_gl_context = rm, .make_current = cur};

enum { W = 160, H = 96, N = W * H, BGRA = 1, RGBA = 67, SHARED = 1 << 20, SW = 1 << 30, TEX = 1 << 3, RT = 1 << 1 };
enum { OUT = 90, VBO = 91, SMALL = 92, STAGE = 93 };   /* resources that every test has */
static uint32_t c[4096]; static int n, bad, ran;
static void put(uint32_t v) { c[n++] = v; } static void putf(float f) { uint32_t v; memcpy(&v, &f, 4); put(v); }
static void cmd(int k, int obj, int len) { put(k | obj << 8 | len << 16); }
static int go(void) { int r = virgl_renderer_submit_cmd(c, 1, n); n = 0; return r; }
static uint32_t *mem[100]; static struct iovec *iov[100];
static void fill(uint32_t *p, uint32_t v) { for (int i = 0; i < N; i++) p[i] = (v + i) * 2654435761u; }
/* a texture with memory of the VM, in pieces if asked */
static void res(int id, int fmt, uint32_t bind, int pieces, size_t bytes) {
   struct virgl_renderer_resource_create_args a = {.handle = id, .target = 2, .format = fmt, .bind = bind, .width = W, .height = H, .depth = 1, .array_size = 1};
   if (virgl_renderer_resource_create(&a, 0, 0)) { printf("can't create %d\n", id); exit(2); }
   mem[id] = calloc(1, N * 4 + 16); iov[id] = calloc(pieces, sizeof(struct iovec)); size_t p = bytes / pieces / 4 * 4; for (int i = 0; i < pieces; i++) iov[id][i] = (struct iovec){(char *)mem[id] + p * i, i == pieces - 1 ? bytes - p * i : p};
   virgl_renderer_resource_attach_iov(id, iov[id], pieces); virgl_renderer_ctx_attach_resource(1, id); }
static void gone(int id) { struct iovec *v; int k; virgl_renderer_resource_detach_iov(id, &v, &k); virgl_renderer_resource_unref(id); free(mem[id]); free(iov[id]); }
static struct virgl_box all = {0, 0, 0, W, H, 1};
static int send(int id) { return virgl_renderer_transfer_write_iov(id, 1, 0, 0, 0, &all, 0, 0, 0); }
static void shader(int h, int type, const char *t) { int l = strlen(t) + 1, d = (l + 3) / 4; cmd(VIRGL_CCMD_CREATE_OBJECT, VIRGL_OBJECT_SHADER, 5 + d); put(h); put(type); put(l); put(300); put(0); memset(c + n, 0, d * 4); memcpy(c + n, t, l); n += d; cmd(VIRGL_CCMD_BIND_SHADER, 0, 2); put(h); put(type); }
static void view(int h, int id, int fmt) { cmd(VIRGL_CCMD_CREATE_OBJECT, VIRGL_OBJECT_SAMPLER_VIEW, 6); put(h); put(id); put(fmt | 2 << 24); put(0); put(0); put(0 | 1 << 3 | 2 << 6 | 3 << 9); }
static void surface(int h, int id, int fmt) { cmd(VIRGL_CCMD_CREATE_OBJECT, VIRGL_OBJECT_SURFACE, 5); put(h); put(id); put(fmt); put(0); put(0); }
static void target(int surf) { cmd(VIRGL_CCMD_SET_FRAMEBUFFER_STATE, 0, 3); put(1); put(0); put(surf); }
static void views(int a, int b) { cmd(VIRGL_CCMD_SET_SAMPLER_VIEWS, 0, 4); put(1); put(0); put(a); put(b); }
static void draw(void) { cmd(VIRGL_CCMD_DRAW_VBO, 0, 12); put(0); put(4); put(5); put(0); put(1); put(0); put(0); put(0); put(0); put(0); put(3); put(0); }
static void copy(int dst, int src) { cmd(VIRGL_CCMD_RESOURCE_COPY_REGION, 0, 13); put(dst); put(0); put(0); put(0); put(0); put(src); put(0); put(0); put(0); put(0); put(W); put(H); put(1); }
static void blit(int dst, int src, int fmt) { cmd(VIRGL_CCMD_BLIT, 0, 21); put(0xf); put(0); put(0); for (int i = 0; i < 2; i++) { put(i ? src : dst); put(0); put(fmt); put(0); put(0); put(0); put(W); put(H); put(1); } }
/* the picture: red and green from the first texture, blue and alpha from the second */
static void setup(void) {
   cmd(VIRGL_CCMD_CREATE_OBJECT, VIRGL_OBJECT_BLEND, 11); put(1); put(0); put(0); for (int i = 0; i < 8; i++) put(0xfu << 27); cmd(VIRGL_CCMD_BIND_OBJECT, VIRGL_OBJECT_BLEND, 1); put(1);
   cmd(VIRGL_CCMD_CREATE_OBJECT, VIRGL_OBJECT_DSA, 5); put(2); for (int i = 0; i < 4; i++) put(0); cmd(VIRGL_CCMD_BIND_OBJECT, VIRGL_OBJECT_DSA, 1); put(2);
   cmd(VIRGL_CCMD_CREATE_OBJECT, VIRGL_OBJECT_RASTERIZER, 9); put(3); put(1 << 1 | 1u << 29); putf(1); put(0); put(0); putf(1); put(0); put(0); put(0); cmd(VIRGL_CCMD_BIND_OBJECT, VIRGL_OBJECT_RASTERIZER, 1); put(3);
   cmd(VIRGL_CCMD_CREATE_OBJECT, VIRGL_OBJECT_VERTEX_ELEMENTS, 5); put(4); put(0); put(0); put(0); put(31 /* RGBA32F */); cmd(VIRGL_CCMD_BIND_OBJECT, VIRGL_OBJECT_VERTEX_ELEMENTS, 1); put(4);
   cmd(VIRGL_CCMD_CREATE_OBJECT, VIRGL_OBJECT_SAMPLER_STATE, 9); put(5); put(2 | 2 << 3 | 2 << 6 | 2 << 11); for (int i = 0; i < 7; i++) put(0); cmd(VIRGL_CCMD_BIND_SAMPLER_STATES, 0, 4); put(1); put(0); put(5); put(5);
   shader(6, 0, "VERT\nDCL IN[0]\nDCL OUT[0], POSITION\nDCL OUT[1], GENERIC[0]\nIMM[0] FLT32 { 0.5, 0.0, 1.0, 0.0}\n  0: MOV OUT[0], IN[0]\n  1: MAD OUT[1], IN[0], IMM[0].xxxx, IMM[0].xxxx\n  2: END\n");
   shader(7, 1, "FRAG\nDCL IN[0], GENERIC[0], LINEAR\nDCL OUT[0], COLOR\nDCL SAMP[0]\nDCL SAMP[1]\nDCL SVIEW[0], 2D, FLOAT\nDCL SVIEW[1], 2D, FLOAT\nDCL TEMP[0..1], LOCAL\n"
             "  0: TEX TEMP[0], IN[0], SAMP[0], 2D\n  1: TEX TEMP[1], IN[0], SAMP[1], 2D\n  2: MOV TEMP[0].zw, TEMP[1].zwzw\n  3: MOV OUT[0], TEMP[0]\n  4: END\n");
   cmd(VIRGL_CCMD_SET_VERTEX_BUFFERS, 0, 3); put(16); put(0); put(VBO); cmd(VIRGL_CCMD_SET_VIEWPORT_STATE, 0, 7); put(0); putf(W / 2.f); putf(H / 2.f); putf(.5); putf(W / 2.f); putf(H / 2.f); putf(.5); }
static uint32_t *got(int id) { static uint32_t b[N]; struct iovec v = {b, sizeof b}; memset(b, 0x5a, sizeof b); if (virgl_renderer_transfer_read_iov(id, 1, 0, W * 4, 0, &all, 0, &v, 1)) memset(b, 0x77, sizeof b); return b; }
static void same(const char *what, const uint32_t *g, const uint32_t *w, uint32_t mask) { int d = 0, at = -1; for (int i = 0; i < N; i++) if ((g[i] ^ w[i]) & mask) { if (at < 0) at = i; d++; } ran++; if (d) { bad++; fflush(stderr); printf("FAIL %s: %d of %d pixels wrong, first at %d,%d: %08x instead of %08x\n", what, d, N, at % W, at / W, g[at], w[at]); } }
static void yes(const char *what, int ok) { ran++; if (!ok) { bad++; printf("FAIL %s\n", what); } }
#define RG 0x0000ffffu
#define BA 0xffff0000u
static uint32_t A[N], B[N], S[N], X[N];
static int hnd = 100;   /* views and surfaces */
/* draw from texture id (and 21, sent as usual), and look at both halves of the colors */
static void look(const char *what, int id, int fmt, const uint32_t *want) { char s[200]; int v = hnd++, w = hnd++; view(v, id, fmt); view(w, 21, RGBA); target(10); views(v, w); draw(); int r = go(); uint32_t *g = got(OUT);
   uint32_t t[N]; for (int i = 0; i < N; i++) t[i] = fmt == BGRA ? (want[i] >> 16 & 255) | (want[i] & 0xff00) : want[i];
   snprintf(s, 200, "%s%s", what, r ? " (command refused)" : ""); same(s, g, t, RG); snprintf(s, 200, "%s: the other texture", what); same(s, g, S, BA); }
static double now(void) { struct timespec t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
int main(int argc, char **argv) {
   EGLint da[] = {0x3203, 0x3489 /* Metal */, EGL_NONE}, k, ca[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE}, xa[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
   PFNEGLGETPLATFORMDISPLAYEXTPROC g = (void *)eglGetProcAddress("eglGetPlatformDisplayEXT"); dpy = g(PLATFORM_ANGLE, 0, da); if (!eglInitialize(dpy, 0, 0) || !eglChooseConfig(dpy, ca, &cfg, 1, &k) || !k) { printf("no EGL\n"); return 2; }
   eglBindAPI(EGL_OPENGL_ES_API); first = eglCreateContext(dpy, cfg, 0, xa); eglMakeCurrent(dpy, 0, 0, first); if (virgl_renderer_init(&dpy, VIRGL_RENDERER_NATIVE_SHARE_TEXTURE, &cb)) return 2; virgl_renderer_context_create(1, 4, "test");
   static float q[16] = {-1, -1, 0, 1, 1, -1, 0, 1, -1, 1, 0, 1, 1, 1, 0, 1}; struct iovec qv = {q, sizeof q}; struct virgl_box qb = {0, 0, 0, sizeof q, 1, 1};
   struct virgl_renderer_resource_create_args va = {.handle = VBO, .target = 0, .format = 64, .bind = 1 << 4, .width = sizeof q, .height = 1, .depth = 1, .array_size = 1}; virgl_renderer_resource_create(&va, 0, 0); virgl_renderer_ctx_attach_resource(1, VBO); virgl_renderer_transfer_write_iov(VBO, 1, 0, 0, 0, &qb, 0, &qv, 1);
   res(OUT, RGBA, TEX | RT, 1, N * 4); res(21, RGBA, TEX, 1, N * 4); fill(S, 555); memcpy(mem[21], S, N * 4); send(21); fill(A, 1); fill(B, 99999); fill(X, 777);
   { uint32_t ver, size; virgl_renderer_get_cap_set(2, &ver, &size); union virgl_caps *caps = calloc(1, size); virgl_renderer_fill_caps(2, ver, caps); void (*gi)(unsigned, int *) = (void *)eglGetProcAddress("glGetIntegerv"); int f = 0, v = 0; eglMakeCurrent(dpy, 0, 0, first); gi(0x8872, &f); gi(0x8B4C, &v);
      char t[100]; snprintf(t, 100, "limit: the guest may use %u textures in a shader, the host allows %d and %d", caps->v2.max_texture_samplers, f, v); yes(t, caps->v2.max_texture_samplers >= 16 && (int)caps->v2.max_texture_samplers <= f && (int)caps->v2.max_texture_samplers <= v); virgl_renderer_force_ctx_0(); free(caps); }
   setup(); surface(10, OUT, RGBA); target(10); if (go()) { printf("setup refused\n"); return 2; }
   res(20, RGBA, TEX, 1, N * 4); memcpy(mem[20], A, N * 4); send(20); look("ordinary texture, sent", 20, RGBA, A); memcpy(mem[20], B, N * 4); look("ordinary texture, memory changed later", 20, RGBA, A); gone(20);   /* the program's own business */
   if (argc > 1) { double t[2]; for (int s = 0; s < 2; s++) { int m = s ? SHARED | SW : 0; res(20, RGBA, TEX | m, 1, N * 4); send(20); view(80, 20, RGBA); view(81, 21, RGBA); views(80, 81); go(); double b = now(); for (int i = 0; i < 20000; i++) draw(), n > 4000 ? go() : 0; go(); t[s] = (now() - b) / 20000 * 1e3; gone(20); cmd(VIRGL_CCMD_DESTROY_OBJECT, VIRGL_OBJECT_SAMPLER_VIEW, 1); put(80); cmd(VIRGL_CCMD_DESTROY_OBJECT, VIRGL_OBJECT_SAMPLER_VIEW, 1); put(81); go(); } printf("one draw: %.2f us ordinary, %.2f us with a shared picture\n", t[0], t[1]); return 0; }
   for (int f = 0; f < 2; f++) for (int sw = 0; sw < 2; sw++) for (int pieces = 1; pieces < 8; pieces += 6) { int fmt = f ? BGRA : RGBA; uint32_t bind = TEX | RT | SHARED | (sw ? SW : 0); char s[200], p[80]; snprintf(p, 80, "%s%s%s", f ? "BGRA" : "RGBA", sw ? ", processor flag" : "", pieces > 1 ? ", in pieces" : "");
#define T(x) (snprintf(s, 200, "%s [%s]", x, p), s)
      res(30, fmt, bind, pieces, N * 4); memcpy(mem[30], A, N * 4); char z[200]; snprintf(z, 200, "%s", T("never sent")); look(z, 30, fmt, A); memcpy(mem[30], B, N * 4); snprintf(z, 200, "%s", T("never sent, changed")); look(z, 30, fmt, B);
      { int v = hnd++, w = hnd++; view(v, 30, fmt); view(w, 21, RGBA); views(v, w); target(10); draw(); go(); memcpy(mem[30], A, N * 4); draw(); go(); uint32_t t[N]; for (int i = 0; i < N; i++) t[i] = f ? (A[i] >> 16 & 255) | (A[i] & 0xff00) : A[i]; same(T("changed between two commands, nothing bound again"), got(OUT), t, RG); same(T("...and the other texture"), got(OUT), S, BA); }
      memcpy(mem[30], B, N * 4); virgl_renderer_transfer_read_iov(30, 1, 0, 0, 0, &all, 0, 0, 0); same(T("reading back leaves the unsent picture alone"), mem[30], B, ~0u); memcpy(mem[30], A, N * 4); same(T("read somewhere else"), got(30), A, ~0u);
      res(31, fmt, TEX | RT, 1, N * 4); memcpy(mem[30], B, N * 4); copy(31, 30); go(); same(T("copied"), got(31), B, ~0u); memcpy(mem[30], A, N * 4); blit(31, 30, fmt); go(); same(T("copied with blit"), got(31), A, ~0u);
      memcpy(mem[30], B, N * 4); send(30); memcpy(mem[30], A, N * 4); { int v = hnd++, w = hnd++; view(v, 21, RGBA); view(w, 21, RGBA); views(v, w); target(10); draw(); go(); }   /* a command that has nothing to do with it */
      snprintf(z, 200, "%s", T(sw ? "sent once, then written again" : "always sent: not fetched on top")); look(z, 30, fmt, sw ? A : B); gone(30);
      /* what the graphics chip (or a command) wrote counts, not the memory */
      static const char *how[] = {"drawn", "copied into", "blitted into", "written by a command", "copied from a staging buffer"}; memcpy(mem[31], B, N * 4); send(31);
      for (int h = 0; h < 5; h++) { res(32, fmt, bind, pieces, N * 4); memcpy(mem[32], X, N * 4); uint32_t want[N]; memcpy(want, B, N * 4);
         if (h == 0) { int sf = hnd++, v = hnd++, w = hnd++; surface(sf, 32, fmt); view(v, 31, fmt); view(w, 31, fmt); target(sf); views(v, w); draw(); } if (h == 1) copy(32, 31); if (h == 2) blit(32, 31, fmt);
         if (h == 3) for (int y = 0; y < H; y++) { cmd(VIRGL_CCMD_RESOURCE_INLINE_WRITE, 0, 11 + W); put(32); put(0); put(0); put(W * 4); put(0); put(0); put(y); put(0); put(W); put(1); put(1); memcpy(c + n, B + y * W, W * 4); n += W; if (n > 3500) go(); }
         if (h == 4) { memcpy(mem[STAGE] = realloc(mem[STAGE], N * 4), B, N * 4); struct virgl_renderer_resource_create_args sa = {.handle = STAGE, .target = 0, .format = 64, .bind = 1 << 19, .width = N * 4, .height = 1, .depth = 1, .array_size = 1}; static struct iovec sv; sv = (struct iovec){mem[STAGE], N * 4}; virgl_renderer_resource_create(&sa, 0, 0); virgl_renderer_resource_attach_iov(STAGE, &sv, 1); virgl_renderer_ctx_attach_resource(1, STAGE);
            cmd(VIRGL_CCMD_COPY_TRANSFER3D, 0, 14); put(32); put(0); put(0); put(0); put(0); put(0); put(0); put(0); put(W); put(H); put(1); put(STAGE); put(0); put(0); }
         int r = go(); if (h == 4) { struct iovec *q1; int q2; virgl_renderer_resource_detach_iov(STAGE, &q1, &q2); virgl_renderer_resource_unref(STAGE); } snprintf(z, 200, "%s%s", T(how[h]), r ? " (refused)" : ""); look(z, 32, fmt, want); snprintf(z, 200, "%s, again", T(how[h])); look(z, 32, fmt, want); virgl_renderer_transfer_read_iov(32, 1, 0, 0, 0, &all, 0, 0, 0); snprintf(z, 200, "%s, read back", T(how[h])); same(z, mem[32], want, ~0u); gone(32); }
      gone(31); }
   /* memory that is too small: no picture, but no crash and no broken context either */
   res(SMALL, RGBA, TEX | SHARED | SW, 1, N * 2); { int v = hnd++, w = hnd++; view(v, SMALL, RGBA); view(w, 21, RGBA); target(10); views(v, w); draw(); yes("memory too small: command accepted", !go()); same("memory too small: the other texture", got(OUT), S, BA); } gone(SMALL);
   res(20, RGBA, TEX, 1, N * 4); memcpy(mem[20], A, N * 4); send(20); look("afterwards", 20, RGBA, A);
   printf("%s %d of %d right\n", bad ? "FAIL" : "ok  ", ran - bad, ran); return !!bad; }
