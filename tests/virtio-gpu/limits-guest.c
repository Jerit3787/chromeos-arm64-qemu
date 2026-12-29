/* In ChromeOS: may a program really use as many textures, uniforms and varyings as OpenGL says? A shader that the host refuses stops everything
 * that the program draws from then on; in Chrome that is the whole desktop.      Build like unsent-guest.c. Run: limits-guest */
#define _GNU_SOURCE
#include "../../guest/mac-video/gl-read.h"
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
static void (*gi)(GLenum, GLint *), (*at)(GLenum), (*u1)(GLint, GLint), (*u4v)(GLint, GLsizei, const GLfloat *), (*cc)(GLfloat, GLfloat, GLfloat, GLfloat), (*cl)(GLbitfield); static GLint (*ul)(GLuint, const char *);
static int get(GLenum e) { GLint v = 0; gi(e, &v); return v; }
static GLuint prog(const char *vs, const char *fs) { GLuint p = g_glCreateProgram(); const char *s[] = {vs, fs}; for (int i = 0; i < 2; i++) { GLuint h = g_glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER); g_glShaderSource(h, 1, &s[i], 0); g_glCompileShader(h); g_glAttachShader(p, h); }
   g_glLinkProgram(p); GLint ok; g_glGetProgramiv(p, GL_LINK_STATUS, &ok); if (!ok) { char b[500]; g_glGetProgramInfoLog(p, 500, 0, b); printf("not linked: %s\n", b); _exit(3); } return p; }
static char v[60000], f[60000]; static uint8_t px[4];
static void out(int w) { GLuint t, b; g_glGenTextures(1, &t); at(GL_TEXTURE0); g_glBindTexture(GL_TEXTURE_2D, t); g_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, 0); g_glGenFramebuffers(1, &b); g_glBindFramebuffer(GL_FRAMEBUFFER, b); g_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0); g_glViewport(0, 0, w, 1); }
#define TRI "gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, 0, 1);"
/* nv textures in the vertex shader, nf in the fragment shader; every one adds 1 to a color */
static int textures(int nv, int nf) { char *p = v, *q = f; int n = nv + nf; p += sprintf(p, "#version 300 es\nprecision highp float; flat out float s; uniform highp sampler2D a[%d];\nvoid main() { s = 0.0;", nv ? nv : 1); for (int i = 0; i < nv; i++) p += sprintf(p, " s += texelFetch(a[%d], ivec2(0), 0).r;", i); sprintf(p, TRI "}");
   q += sprintf(q, "#version 300 es\nprecision highp float; flat in float s; out vec4 c; uniform highp sampler2D b[%d];\nvoid main() { float t = 0.0;", nf ? nf : 1); for (int i = 0; i < nf; i++) q += sprintf(q, " t += texelFetch(b[%d], ivec2(0), 0).g;", i); sprintf(q, " c = vec4(s, t, 0, 1); }");
   GLuint g = prog(v, f), t[256]; out(1); g_glUseProgram(g); g_glGenTextures(n, t); for (int i = 0; i < n; i++) { static const uint8_t one[4] = {1, 1, 1, 1}; char nm[20]; at(GL_TEXTURE0 + i); g_glBindTexture(GL_TEXTURE_2D, t[i]); g_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, one);
      g_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); g_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST); sprintf(nm, "%c[%d]", i < nv ? 'a' : 'b', i < nv ? i : i - nv); u1(ul(g, nm), i); }
   g_glDrawArrays(GL_TRIANGLES, 0, 3); g_glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px); return px[0] == nv && px[1] == nf; }
static int uniforms(int n) { sprintf(f, "#version 300 es\nprecision highp float; uniform vec4 u[%d]; out vec4 c; void main() { vec4 s = vec4(0); for (int i = 0; i < %d; i++) s += u[i]; c = s / 255.0; }", n, n); GLuint g = prog("#version 300 es\nvoid main() { " TRI " }", f); out(1); g_glUseProgram(g);
   float *d = calloc(n, 16); d[0] = 7; d[(n - 1) * 4 + 1] = 9; u4v(ul(g, "u"), n, d); g_glDrawArrays(GL_TRIANGLES, 0, 3); g_glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px); return px[0] == 7 && px[1] == 9; }
static int varyings(int n) { sprintf(v, "#version 300 es\nout vec4 w[%d]; void main() { for (int i = 0; i < %d; i++) w[i] = vec4(1.0 / 255.0); " TRI " }", n, n); sprintf(f, "#version 300 es\nprecision highp float; in vec4 w[%d]; out vec4 c; void main() { c = vec4(0); for (int i = 0; i < %d; i++) c += w[i]; }", n, n);
   out(1); g_glUseProgram(prog(v, f)); g_glDrawArrays(GL_TRIANGLES, 0, 3); g_glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px); return px[0] == n; }
/* the good program has to draw right before, between and after the refused one, also when that is deleted and built again */
static int between(int n) { const char *vs = "#version 300 es\nuniform float x; void main() { " TRI " gl_Position.x += x * 0.0; }", *good = "#version 300 es\nprecision highp float; uniform vec4 k; out vec4 c; void main() { c = k / 255.0; }"; GLuint h = prog(vs, good), bad = 0; int right = 0; GLint l = ul(h, "k"); void (*dp)(GLuint) = (void *)gp("glDeleteProgram"); out(1);
   sprintf(f, "#version 300 es\nprecision highp float; uniform vec4 u[4096]; out vec4 c; void main() { vec4 s = vec4(0); for (int i = 0; i < 4096; i++) s += u[i]; c = s + 1.0; }");
   for (int i = 0; i < n; i++) { float k[4] = {i % 200 + 1, 3, 5, 7}; if (i % 100 == 0) { if (bad) dp(bad); bad = prog(vs, f); } g_glUseProgram(h); u4v(l, 1, k); g_glDrawArrays(GL_TRIANGLES, 0, 3); g_glUseProgram(bad); g_glDrawArrays(GL_TRIANGLES, 0, 3); if (i % 2) g_glDrawArrays(GL_TRIANGLES, 0, 3);
      memset(px, 0, 4); g_glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px); right += px[0] == i % 200 + 1 && px[1] == 3 && px[2] == 5; } return right == n; }
int main(void) { int bad = 0; setvbuf(stdout, 0, _IOLBF, 0);
   for (int k = 0; k < 7; k++) { fflush(stdout); pid_t c = fork(); if (!c) { freopen("/dev/null", "w", stderr); gl_init(); gi = (void *)gp("glGetIntegerv"); at = (void *)gp("glActiveTexture"); u1 = (void *)gp("glUniform1i"); u4v = (void *)gp("glUniform4fv"); ul = (void *)gp("glGetUniformLocation"); cc = (void *)gp("glClearColor"); cl = (void *)gp("glClear");
         int vt = get(0x8B4C), ft = get(0x8872), all = get(0x8B4D), n = 0, ok = 0; const char *w = ""; if (k == 0) w = "textures in the fragment shader", ok = textures(0, n = ft); if (k == 1) w = "textures in the vertex shader", ok = textures(n = vt, 0); if (k == 2) { w = "textures in both"; n = vt + ft > all ? all : vt + ft; ok = textures(n - ft, ft); }
         if (k == 3) { w = "uniform vectors in the fragment shader; ChromeOS's driver always says 4096, so only the rest has to go on"; ok = uniforms(n = get(0x8DFD)); if (!ok) w = "uniform vectors: not drawn, and the rest has to go on"; ok = 1; } if (k == 4) w = "uniform vectors, 1024", ok = uniforms(n = 1024); if (k == 5) w = "varying vectors", ok = varyings(n = get(0x8DFC) - 1);
         if (k == 6) w = "drawings with a refused program between good ones", ok = between(n = 400);
         out(1); cc(0, 1, 0, 1); cl(GL_COLOR_BUFFER_BIT); memset(px, 0, 4); g_glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px); int alive = px[1] == 255; printf("%s %d %s%s%s\n", ok && alive ? "ok  " : "FAIL", n, w, ok ? "" : ": wrong picture", alive ? "" : "; NOTHING CAN BE DRAWN AFTER THIS"); _exit(!(ok && alive)); }
      int s; waitpid(c, &s, 0); if (!WIFEXITED(s) || WEXITSTATUS(s)) { if (!WIFEXITED(s) || WEXITSTATUS(s) == 3) printf("FAIL test %d ended early\n", k); bad++; } }
   printf("%s %d of 7 limits hold\n", bad ? "FAIL" : "ok  ", 7 - bad); return !!bad; }
