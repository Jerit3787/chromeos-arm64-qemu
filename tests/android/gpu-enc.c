/*
 * Encode pictures drawn by the GPU in Android, as fast as it goes, like an app that records its own drawing.
 *   gpu-enc CODEC WxH PICTURES OUT.h264      in Android, as shell (adb)
 * Each picture has 8x8 blocks of plain color, all different in the next one; gpu-enc-check.py checks them.
 * Build: aarch64-linux-android33-clang -O2 -o gpu-enc gpu-enc.c -lmediandk -landroid -lEGL -lGLESv2
 */
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <dlfcn.h>
#include <media/NdkMediaCodec.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static void die(const char *s) { printf("FAIL %s\n", s); fflush(stdout); _exit(1); }

static AMediaCodec *codec;
static FILE *out;
static int got;
static double last, first, step[100];

static void *drain(void *arg)
{
    (void)arg;
    for (double limit = now() + 40;;) {
        AMediaCodecBufferInfo i;
        ssize_t n = AMediaCodec_dequeueOutputBuffer(codec, &i, 100000);

        if (now() > limit) die("no end of the stream");
        if (n < 0) continue;
        size_t size;
        uint8_t *p = AMediaCodec_getOutputBuffer(codec, n, &size);
        if (i.size) fwrite(p + i.offset, 1, i.size, out);
        if (i.size && !(i.flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG)) { last = now(); if (!got++) first = last; if (got % 50 == 0 && got / 50 < 100) step[got / 50] = last; }
        AMediaCodec_releaseOutputBuffer(codec, n, false);
        if (i.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) return 0;
    }
}

int main(int c, char **v)
{
    int w = 0, h = 0, n = 0;
    if (c != 5 || sscanf(v[2], "%dx%d", &w, &h) != 2 || !(n = atoi(v[3])) || !(out = fopen(v[4], "wb"))) die("usage");
    void *b = dlopen("libbinder_ndk.so", RTLD_NOW);
    void (*pool)(void) = b ? (void (*)(void))dlsym(b, "ABinderProcess_startThreadPool") : 0;
    if (pool) pool();

    if (!(codec = AMediaCodec_createCodecByName(v[1]))) die("no such codec");
    AMediaFormat *f = AMediaFormat_new();
    AMediaFormat_setString(f, "mime", "video/avc");
    AMediaFormat_setInt32(f, "width", w);
    AMediaFormat_setInt32(f, "height", h);
    AMediaFormat_setInt32(f, "color-format", 0x7f000789);   /* a surface */
    AMediaFormat_setInt32(f, "bitrate", 20000000);
    AMediaFormat_setInt32(f, "frame-rate", 60);
    AMediaFormat_setInt32(f, "i-frame-interval", 1);
    if (AMediaCodec_configure(codec, f, 0, 0, AMEDIACODEC_CONFIGURE_FLAG_ENCODE)) die("configure");
    ANativeWindow *win;
    if (AMediaCodec_createInputSurface(codec, &win) || AMediaCodec_start(codec)) die("start");

    EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLConfig cfg = 0;
    EGLint k = 0, ca[] = {EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_RECORDABLE_ANDROID, 1, EGL_NONE};
    EGLint xa[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    if (!eglInitialize(d, 0, 0) || !eglChooseConfig(d, ca, &cfg, 1, &k) || !k) die("EGL");
    EGLSurface s = eglCreateWindowSurface(d, cfg, win, 0);
    if (!eglMakeCurrent(d, s, s, eglCreateContext(d, cfg, 0, xa))) die("EGL surface");
    PFNEGLPRESENTATIONTIMEANDROIDPROC when = (void *)eglGetProcAddress("eglPresentationTimeANDROID");

    pthread_t t;
    pthread_create(&t, 0, drain, 0);
    double start = now(), slow = 0;
    for (int i = 0; i < n; i++) {
        double a = now();
        glEnable(GL_SCISSOR_TEST);
        for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) {
            int q = i * 37 + y * 8 * 11 + x * 53;
            glScissor(x * w / 8, h - (y + 1) * h / 8, w / 8 + 1, h / 8 + 1);
            glClearColor((40 + q % 170) / 255.f, (40 + q * 7 % 170) / 255.f, (40 + q * 13 % 170) / 255.f, 1);
            glClear(GL_COLOR_BUFFER_BIT);
        }
        when(d, s, (int64_t)i * 1000000000 / 60);
        if (!eglSwapBuffers(d, s)) die("swap");
        if (now() - a > slow) slow = now() - a;
    }
    AMediaCodec_signalEndOfInputStream(codec);
    pthread_join(t, 0);
    fclose(out);
    printf("%s %dx%d: %d of %d pictures, %.0f/s, longest wait %.0f ms, %s\n", v[1], w, h, got, n, got / (last - start), slow * 1e3, glGetString(GL_RENDERER));
    printf("  first picture after %.0f ms, then pictures/s for each 50:", (first - start) * 1e3);
    for (int i = 1; i <= got / 50 && i < 100; i++) printf(" %.0f", 50 / (step[i] - (i > 1 ? step[i - 1] : start)));
    printf("\n");
    fflush(stdout);
    _exit(got != n);
}
