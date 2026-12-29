// webgl-msaa.c: draws as WebGL with smooth edges does in Android's web view: ANGLE on Vulkan, EXT_multisampled_render_to_texture, depth and
// stencil. Uses the ANGLE of ChromeOS's Chrome. Needs VK_DRIVER_FILES for the Venus driver (see README.md). Run it from /opt/google/chrome.
#define EGL_EGLEXT_PROTOTYPES
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef EGL_PLATFORM_ANGLE_ANGLE
#define EGL_PLATFORM_ANGLE_ANGLE 0x3202
#define EGL_PLATFORM_ANGLE_TYPE_ANGLE 0x3203
#define EGL_PLATFORM_ANGLE_TYPE_VULKAN_ANGLE 0x3450
#endif
#define W 592
#define H 1024
static void *egl; static __eglMustCastToProperFunctionPointerType (*gpa)(const char *);
#define F(T, n) T n = (T)gpa(#n); if (!n) { puts("FAIL no " #n); return 1; }
static int bad; static unsigned char px[W * H * 4];

int main(int argc, char **argv) { // with a number (0 to 5): only that case
    int only = argc > 1 ? atoi(argv[1]) : -1;
    setvbuf(stdout, 0, _IONBF, 0);
    egl = dlopen("./libEGL.so", RTLD_NOW); if (!egl) { printf("FAIL %s\n", dlerror()); return 1; }
    gpa = dlsym(egl, "eglGetProcAddress");
    F(PFNEGLGETPLATFORMDISPLAYPROC, eglGetPlatformDisplay); F(PFNEGLINITIALIZEPROC, eglInitialize); F(PFNEGLCHOOSECONFIGPROC, eglChooseConfig);
    F(PFNEGLCREATECONTEXTPROC, eglCreateContext); F(PFNEGLCREATEPBUFFERSURFACEPROC, eglCreatePbufferSurface); F(PFNEGLMAKECURRENTPROC, eglMakeCurrent); F(PFNEGLGETERRORPROC, eglGetError);
    const EGLAttrib da[] = {EGL_PLATFORM_ANGLE_TYPE_ANGLE, EGL_PLATFORM_ANGLE_TYPE_VULKAN_ANGLE, EGL_NONE};
    EGLDisplay d = eglGetPlatformDisplay(EGL_PLATFORM_ANGLE_ANGLE, (void *)EGL_DEFAULT_DISPLAY, da); if (!eglInitialize(d, 0, 0)) { printf("FAIL eglInitialize 0x%x\n", eglGetError()); return 1; }
    EGLConfig c; EGLint n; const EGLint ca[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    n = 0; eglChooseConfig(d, ca, &c, 1, &n); if (!n) { printf("FAIL no config 0x%x\n", eglGetError()); return 1; } const EGLint cc[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE}, sa[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    EGLContext x = eglCreateContext(d, c, 0, cc); if (!x) { printf("FAIL eglCreateContext 0x%x\n", eglGetError()); return 1; } EGLSurface s = eglCreatePbufferSurface(d, c, sa); if (!eglMakeCurrent(d, s, s, x)) { printf("FAIL eglMakeCurrent 0x%x\n", eglGetError()); return 1; }
#define G(T, n) F(T, n)
    G(PFNGLGETSTRINGPROC, glGetString); G(PFNGLGENTEXTURESPROC, glGenTextures); G(PFNGLBINDTEXTUREPROC, glBindTexture); G(PFNGLTEXIMAGE2DPROC, glTexImage2D);
    G(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers); G(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer); G(PFNGLGENRENDERBUFFERSPROC, glGenRenderbuffers); G(PFNGLBINDRENDERBUFFERPROC, glBindRenderbuffer);
    G(PFNGLFRAMEBUFFERTEXTURE2DMULTISAMPLEEXTPROC, glFramebufferTexture2DMultisampleEXT); G(PFNGLRENDERBUFFERSTORAGEMULTISAMPLEEXTPROC, glRenderbufferStorageMultisampleEXT);
    G(PFNGLFRAMEBUFFERRENDERBUFFERPROC, glFramebufferRenderbuffer); G(PFNGLFRAMEBUFFERTEXTURE2DPROC, glFramebufferTexture2D); G(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus);
    G(PFNGLVIEWPORTPROC, glViewport); G(PFNGLCLEARCOLORPROC, glClearColor); G(PFNGLCLEARPROC, glClear); G(PFNGLENABLEPROC, glEnable); G(PFNGLDISABLEPROC, glDisable); G(PFNGLREADPIXELSPROC, glReadPixels); G(PFNGLGETERRORPROC, glGetError);
    G(PFNGLCREATESHADERPROC, glCreateShader); G(PFNGLSHADERSOURCEPROC, glShaderSource); G(PFNGLCOMPILESHADERPROC, glCompileShader); G(PFNGLCREATEPROGRAMPROC, glCreateProgram); G(PFNGLATTACHSHADERPROC, glAttachShader);
    G(PFNGLLINKPROGRAMPROC, glLinkProgram); G(PFNGLUSEPROGRAMPROC, glUseProgram); G(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation); G(PFNGLUNIFORM4FPROC, glUniform4f); G(PFNGLDRAWARRAYSPROC, glDrawArrays);
    G(PFNGLFLUSHPROC, glFlush); G(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer); G(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray); G(PFNGLGETATTRIBLOCATIONPROC, glGetAttribLocation); G(PFNGLDEPTHFUNCPROC, glDepthFunc);
    const char *name = (char *)glGetString(GL_RENDERER);
    if (!name) { printf("FAIL no renderer, EGL error 0x%x, GL error 0x%x\n", eglGetError(), glGetError()); return 1; }
    printf("%s, %s\n", name, glGetString(GL_VERSION));
    if (!strstr((char *)glGetString(GL_EXTENSIONS), "GL_EXT_multisampled_render_to_texture")) { puts("FAIL no EXT_multisampled_render_to_texture"); return 1; }

    // A rectangle: u.xy its left bottom corner, u.z its size, u.w its depth
    const char *v = "uniform vec4 u;attribute vec2 p;void main(){gl_Position=vec4(u.xy+p*u.z,u.w,1);}", *f = "precision mediump float;uniform vec4 k;void main(){gl_FragColor=k;}";
    GLuint pr = glCreateProgram(), sh; sh = glCreateShader(GL_VERTEX_SHADER); glShaderSource(sh, 1, &v, 0); glCompileShader(sh); glAttachShader(pr, sh);
    sh = glCreateShader(GL_FRAGMENT_SHADER); glShaderSource(sh, 1, &f, 0); glCompileShader(sh); glAttachShader(pr, sh); glLinkProgram(pr); glUseProgram(pr);
    static const float corner[] = {0, 0, 1, 0, 0, 1, 1, 1}; GLint a = glGetAttribLocation(pr, "p"); glEnableVertexAttribArray(a); glVertexAttribPointer(a, 2, GL_FLOAT, 0, 0, corner);
    GLint u = glGetUniformLocation(pr, "u"), k = glGetUniformLocation(pr, "k");
#define DRAW(l, b, z, dep, r, g, bl) (glUniform4f(u, l, b, z, dep), glUniform4f(k, r, g, bl, 1), glDrawArrays(GL_TRIANGLE_STRIP, 0, 4))
#define AT(X, Y) (px + ((Y) * W + (X)) * 4)
#define IS(name, X, Y, r, g, b) do { unsigned char *q = AT(X, Y); int ok = abs(q[0] - (r)) < 3 && abs(q[1] - (g)) < 3 && abs(q[2] - (b)) < 3; bad |= !ok; \
        printf("%s %s: %d,%d,%d,%d\n", ok ? "ok  " : "FAIL", name, q[0], q[1], q[2], q[3]); } while (0)

    for (int samples = 0; samples <= 4; samples += 4) for (int split = 0; split < 3; split++) { if (only >= 0 && only != (samples ? 3 : 0) + split) continue; // split: 0 all in one pass, 1 flush between, 2 read between
        GLuint t, fb, rb, rf; glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, 0);
        glGenFramebuffers(1, &fb); glBindFramebuffer(GL_FRAMEBUFFER, fb); glGenRenderbuffers(1, &rb); glBindRenderbuffer(GL_RENDERBUFFER, rb);
        glFramebufferTexture2DMultisampleEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0, samples); glRenderbufferStorageMultisampleEXT(GL_RENDERBUFFER, samples, GL_DEPTH24_STENCIL8_OES, W, H);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rb); glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, rb);
        printf("-- %d samples, %s: framebuffer 0x%x\n", samples, split == 0 ? "one pass" : split == 1 ? "flush between" : "read between", glCheckFramebufferStatus(GL_FRAMEBUFFER));
        glViewport(0, 0, W, H); glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LESS); glClearColor(0, 0, 1, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        DRAW(-1.f, -1.f, 1.f, 0.f, 1, 0, 0);                  // red, bottom left
        if (split == 1) { glBindFramebuffer(GL_FRAMEBUFFER, 0); glClear(GL_COLOR_BUFFER_BIT); glFlush(); glBindFramebuffer(GL_FRAMEBUFFER, fb); }
        if (split == 2) glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
        DRAW(0.f, 0.f, 1.f, 0.f, 0, 1, 0);                    // green, top right: must not lose the red one
        DRAW(-1.f, -1.f, 2.f, .5f, 1, 1, 1);                  // white behind both: fills only the rest, if the depth was kept
        glGenFramebuffers(1, &rf); glBindFramebuffer(GL_FRAMEBUFFER, rf); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0);
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px); GLenum e = glGetError(); if (e) { printf("FAIL GL error 0x%x\n", e); bad = 1; }
        IS("red", W / 4, H / 4, 255, 0, 0); IS("green", W * 3 / 4, H * 3 / 4, 0, 255, 0); IS("white", W / 4, H * 3 / 4, 255, 255, 255);
    }
    return bad;
}
