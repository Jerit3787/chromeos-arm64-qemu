/* Sample a dma-buf in OpenGL (with virtio-gpu: on the Mac's GPU, from its own copy) and read the result. */
#pragma once
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#define F(type, name) static type p_##name
#define L(type, name) p_##name = (type)gp(#name)
static EGLDisplay gl_dpy; static GLuint gl_prog[2], gl_fbo, gl_out;
F(PFNEGLCREATEIMAGEKHRPROC, eglCreateImageKHR); F(PFNEGLDESTROYIMAGEKHRPROC, eglDestroyImageKHR); F(PFNGLEGLIMAGETARGETTEXTURE2DOESPROC, glEGLImageTargetTexture2DOES);
typedef __eglMustCastToProperFunctionPointerType (*gp_t)(const char *); static gp_t gp;
#define G(ret, name, args) static ret (*g_##name) args
G(void, glGenTextures, (GLsizei, GLuint *)); G(void, glBindTexture, (GLenum, GLuint)); G(void, glTexParameteri, (GLenum, GLenum, GLint)); G(void, glDeleteTextures, (GLsizei, const GLuint *));
G(void, glTexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)); G(void, glGenFramebuffers, (GLsizei, GLuint *)); G(void, glBindFramebuffer, (GLenum, GLuint));
G(void, glFramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)); G(void, glViewport, (GLint, GLint, GLsizei, GLsizei)); G(void, glDrawArrays, (GLenum, GLint, GLsizei));
G(void, glReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *)); G(GLuint, glCreateShader, (GLenum)); G(void, glShaderSource, (GLuint, GLsizei, const char *const *, const GLint *));
G(void, glCompileShader, (GLuint)); G(GLuint, glCreateProgram, (void)); G(void, glAttachShader, (GLuint, GLuint)); G(void, glLinkProgram, (GLuint)); G(void, glUseProgram, (GLuint)); G(GLenum, glGetError, (void));
G(void, glGetProgramiv, (GLuint, GLenum, GLint *)); G(void, glGetProgramInfoLog, (GLuint, GLsizei, GLsizei *, char *)); G(const GLubyte *, glGetString, (GLenum));
static GLuint gl_program(const char *fs) {
   static const char *vs = "#version 300 es\nvoid main() { gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, 0, 1); }";
   GLuint p = g_glCreateProgram(); for (int i = 0; i < 2; i++) { GLuint s = g_glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER); g_glShaderSource(s, 1, i ? &fs : &vs, NULL); g_glCompileShader(s); g_glAttachShader(p, s); }
   g_glLinkProgram(p); GLint ok; g_glGetProgramiv(p, GL_LINK_STATUS, &ok); if (!ok) { char b[999]; g_glGetProgramInfoLog(p, 999, NULL, b); puts(b); exit(1); } return p;
}
static void gl_init(void) {
   void *e = dlopen("libEGL.so.1", RTLD_NOW | RTLD_GLOBAL); if (!e) { puts(dlerror()); exit(1); } gp = (gp_t)dlsym(e, "eglGetProcAddress");
#define E(name) typeof(&name) name##_ = (typeof(&name))dlsym(e, #name)
   E(eglInitialize); E(eglBindAPI); E(eglCreateContext); E(eglMakeCurrent); E(eglChooseConfig);
   PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)gp("eglGetPlatformDisplayEXT"); gl_dpy = gpd(EGL_PLATFORM_SURFACELESS_MESA, NULL, NULL);
   if (!eglInitialize_(gl_dpy, NULL, NULL)) { puts("no EGL"); exit(1); } eglBindAPI_(EGL_OPENGL_ES_API);
   EGLint ca[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE}; EGLContext c = eglCreateContext_(gl_dpy, EGL_NO_CONFIG_KHR, NULL, ca);
   if (!c || !eglMakeCurrent_(gl_dpy, NULL, NULL, c)) { puts("no context"); exit(1); }
   L(PFNEGLCREATEIMAGEKHRPROC, eglCreateImageKHR); L(PFNEGLDESTROYIMAGEKHRPROC, eglDestroyImageKHR); L(PFNGLEGLIMAGETARGETTEXTURE2DOESPROC, glEGLImageTargetTexture2DOES);
#define X(n) g_##n = (typeof(g_##n))gp(#n)
   X(glGenTextures); X(glBindTexture); X(glTexParameteri); X(glDeleteTextures); X(glTexImage2D); X(glGenFramebuffers); X(glBindFramebuffer); X(glFramebufferTexture2D); X(glViewport); X(glDrawArrays); X(glReadPixels);
   X(glCreateShader); X(glShaderSource); X(glCompileShader); X(glCreateProgram); X(glAttachShader); X(glLinkProgram); X(glUseProgram); X(glGetError); X(glGetProgramiv); X(glGetProgramInfoLog); X(glGetString);
   gl_prog[0] = gl_program("#version 300 es\nprecision highp float; uniform highp sampler2D t; out vec4 c; void main() { c = texelFetch(t, ivec2(gl_FragCoord.xy), 0); }");
   gl_prog[1] = gl_program("#version 300 es\n#extension GL_OES_EGL_image_external_essl3 : require\nprecision highp float; uniform samplerExternalOES t; out vec4 c; void main() { c = texture(t, gl_FragCoord.xy / vec2(textureSize(t, 0))); }");
   g_glGenFramebuffers(1, &gl_fbo); g_glGenTextures(1, &gl_out); fprintf(stderr, "%s\n", g_glGetString(GL_RENDERER));
}
/* @out: w * h RGBA pixels */
static void gl_read(int fd, uint32_t fourcc, uint32_t w, uint32_t h, int n, const uint32_t *offset, const uint32_t *stride, uint8_t *out) {
   EGLint a[40] = {EGL_WIDTH, w, EGL_HEIGHT, h, EGL_LINUX_DRM_FOURCC_EXT, fourcc, EGL_YUV_COLOR_SPACE_HINT_EXT, EGL_ITU_REC601_EXT, EGL_SAMPLE_RANGE_HINT_EXT, EGL_YUV_NARROW_RANGE_EXT}; int k = 10;
   for (int i = 0; i < n; i++) { a[k++] = EGL_DMA_BUF_PLANE0_FD_EXT + 3 * i; a[k++] = fd; a[k++] = EGL_DMA_BUF_PLANE0_OFFSET_EXT + 3 * i; a[k++] = offset[i]; a[k++] = EGL_DMA_BUF_PLANE0_PITCH_EXT + 3 * i; a[k++] = stride[i]; }
   a[k] = EGL_NONE; GLenum t = n > 1 ? GL_TEXTURE_EXTERNAL_OES : GL_TEXTURE_2D; GLuint tex;
   EGLImageKHR im = p_eglCreateImageKHR(gl_dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, a); if (!im) { puts("can't import the buffer in EGL"); exit(1); }
   g_glBindTexture(GL_TEXTURE_2D, gl_out); g_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL); g_glBindFramebuffer(GL_FRAMEBUFFER, gl_fbo); g_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gl_out, 0);
   g_glGenTextures(1, &tex); g_glBindTexture(GL_TEXTURE_2D, 0); g_glBindTexture(t, tex); g_glTexParameteri(t, GL_TEXTURE_MIN_FILTER, GL_NEAREST); g_glTexParameteri(t, GL_TEXTURE_MAG_FILTER, GL_NEAREST); p_glEGLImageTargetTexture2DOES(t, im);
   g_glUseProgram(gl_prog[n > 1]); g_glViewport(0, 0, w, h); g_glDrawArrays(GL_TRIANGLES, 0, 3); g_glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, out);
   GLenum e = g_glGetError(); if (e) printf("GL error %#x\n", e); g_glDeleteTextures(1, &tex); p_eglDestroyImageKHR(gl_dpy, im);
}
/* Compare with BT.601 done here; chroma is only right on average, as drivers differ in how they place it. */
static double gl_rgb_error(const uint8_t *rgba, uint32_t w, uint32_t h, const uint8_t *y, uint32_t ys, const uint8_t *u, const uint8_t *v, uint32_t cs, int cstep) {
   double sum = 0; for (uint32_t j = 0; j < h; j++) for (uint32_t i = 0; i < w; i++) { double Y = 1.164 * (y[j * ys + i] - 16), U = u[j / 2 * cs + i / 2 * cstep] - 128., V = v[j / 2 * cs + i / 2 * cstep] - 128., c[3] = {Y + 1.596 * V, Y - .392 * U - .813 * V, Y + 2.017 * U};
      for (int k = 0; k < 3; k++) { double e = c[k] < 0 ? 0 : c[k] > 255 ? 255 : c[k]; e -= rgba[(j * w + i) * 4 + k]; sum += e < 0 ? -e : e; } }
   return sum / (3. * w * h);
}
#undef F
#undef E
#undef G
