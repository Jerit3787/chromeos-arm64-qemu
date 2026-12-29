/* Starting a program's graphics must always work. On the Mac, without a VM: makes a Venus context, asks it for its first shared memory as Mesa does, ends it,
 * again and again. macOS can break a socket that is handed to another process and closed at once by the sender; the render server did that with each context's
 * connection. Usage: start-many [seconds [noise]]   noise = 1: another thread hands sockets around too, which makes it more likely. (exit 0 = pass) */
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <virglrenderer.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static volatile int stop; static char last[4][160]; static int nlast;
static void log_cb(enum virgl_log_level_flags level, const char *msg, void *u) { (void)level; (void)u; snprintf(last[nlast++ % 4], sizeof last[0], "%s", msg); }
static void fence(void *c, uint32_t f) { (void)c; (void)f; }
static void ctx_fence(void *c, uint32_t ctx, uint32_t ring, uint64_t f) { (void)c; (void)ctx; (void)ring; (void)f; }

static void *noise(void *u) { // a socket in another socket's queue, whose sender has closed it
    while (!stop) {
        int a[2], b[2]; char c = 0, buf[CMSG_SPACE(sizeof(int))] = {0};
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, a) || socketpair(AF_UNIX, SOCK_STREAM, 0, b)) continue;
        struct msghdr m = {.msg_iov = &(struct iovec){&c, 1}, .msg_iovlen = 1, .msg_control = buf, .msg_controllen = sizeof buf};
        struct cmsghdr *h = CMSG_FIRSTHDR(&m); h->cmsg_level = SOL_SOCKET; h->cmsg_type = SCM_RIGHTS; h->cmsg_len = CMSG_LEN(sizeof(int)); memcpy(CMSG_DATA(h), &b[0], sizeof(int));
        sendmsg(a[0], &m, 0); close(b[0]); close(b[1]); close(a[0]); close(a[1]); usleep(20);
    }
    return u;
}

int main(int argc, char **argv) {
    double secs = argc > 1 ? atof(argv[1]) : 10; int n = 0, bad = 0; pthread_t t;
    static struct virgl_renderer_callbacks cb = {.version = 3, .write_fence = fence, .write_context_fence = ctx_fence};
    virgl_set_log_callback(log_cb, NULL, NULL);
    int r = virgl_renderer_init(&cb, VIRGL_RENDERER_VENUS | VIRGL_RENDERER_NO_VIRGL | VIRGL_RENDERER_RENDER_SERVER | VIRGL_RENDERER_THREAD_SYNC | VIRGL_RENDERER_ASYNC_FENCE_CB, &cb);
    if (r) { printf("FAIL init %d: %s\n", r, last[0]); return 1; }
    if (argc > 2 && atoi(argv[2])) pthread_create(&t, NULL, noise, NULL);
    double start = now();
    for (; now() < start + secs; n++) {
        uint32_t id = n + 1; nlast = 0; memset(last, 0, sizeof last);
        struct virgl_renderer_resource_create_blob_args a = {.res_handle = id, .ctx_id = id, .blob_mem = VIRGL_RENDERER_BLOB_MEM_HOST3D, .blob_flags = VIRGL_RENDERER_BLOB_FLAG_USE_MAPPABLE, .size = 1 << 17};
        r = virgl_renderer_context_create_with_flags(id, 4 /* venus */, 4, "test");
        if (!r) { r = virgl_renderer_resource_create_blob(&a); if (!r) virgl_renderer_resource_unref(id); virgl_renderer_context_destroy(id); }
        if (r && bad++ < 3) printf("  start %d failed (%d): %s| %s| %s\n", n, r, last[0], last[1], last[2]);
    }
    stop = 1; printf("%s  %d starts in %.0f s, %d failed\n", bad || !n ? "FAIL" : "ok  ", n, now() - start, bad); fflush(stdout); _exit(bad || !n);
}
