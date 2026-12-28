/* Give Chrome (exo) a YV12 dma-buf in a window, like Android does for apps that decode video themselves. Raw Wayland, no libraries but libgbm.
 * usage: exo-yv12 SECONDS [nv12]: nv12 is a hardware decoder's buffer for a window of its own (SurfaceView), asked for with SCANOUT.
 *   The window must show color bars; the rest of the screen must stay as it is. */
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
static int s; static uint32_t next = 2, comp, xdg, dmabuf, conf, closed, err; static struct { uint32_t name, ver; } g[3]; static const char *want[] = {"wl_compositor", "xdg_wm_base", "zwp_linux_dmabuf_v1"};
static void send_(uint32_t id, int op, const void *a, int n, int fd) {
   uint32_t m[64] = {id, (n + 8) << 16 | op}; memcpy(m + 2, a, n); struct iovec v = {m, n + 8}; char c[CMSG_SPACE(4)] = {0}; struct msghdr h = {.msg_iov = &v, .msg_iovlen = 1};
   if (fd >= 0) { h.msg_control = c; h.msg_controllen = sizeof c; struct cmsghdr *k = CMSG_FIRSTHDR(&h); k->cmsg_level = SOL_SOCKET; k->cmsg_type = SCM_RIGHTS; k->cmsg_len = CMSG_LEN(4); memcpy(CMSG_DATA(k), &fd, 4); }
   if (sendmsg(s, &h, MSG_NOSIGNAL) < 0) { perror("send"); exit(1); }
}
#define S(id, op, ...) do { uint32_t a_[] = {__VA_ARGS__}; send_(id, op, a_, sizeof a_, -1); } while (0)
static uint32_t surf, xsurf, top;
static void events(int ms) {
   static char b[65536]; static int have; struct pollfd p = {s, POLLIN}; while (poll(&p, 1, ms) > 0) {
      int n = recv(s, b + have, sizeof b - have, 0); if (n <= 0) { puts("Chrome closed the connection"); exit(1); } have += n; int o = 0;
      while (have - o >= 8) { uint32_t *m = (uint32_t *)(b + o); int len = m[1] >> 16, op = m[1] & 0xffff; if (have - o < len) break;
         if (m[0] == 1 && op == 0) { printf("error: object %u code %u %s\n", m[2], m[3], (char *)(m + 5)); err = 1; }
         if (m[0] == 2 && op == 0) for (int i = 0; i < 3; i++) if (!strcmp((char *)(m + 4), want[i])) g[i].name = m[2], g[i].ver = m[4 + (m[3] + 3) / 4];
         if (m[0] == xdg && op == 0 && xdg) S(xdg, 3, m[2]); if (m[0] == xsurf && op == 0 && xsurf) { S(xsurf, 4, m[2]); conf = 1; } if (m[0] == top && op == 1 && top) closed = 1;
         o += len; }
      memmove(b, b + o, have -= o); ms = 0; }
}
static uint32_t bind_(int i, uint32_t ver) { uint32_t a[32] = {g[i].name, strlen(want[i]) + 1}; strcpy((char *)(a + 2), want[i]); int w = 2 + (a[1] + 3) / 4; a[w++] = ver; a[w++] = ++next; send_(2, 0, a, w * 4, -1); return next; }
int main(int c, char **v) {
   s = socket(AF_UNIX, SOCK_STREAM, 0); struct sockaddr_un a = {AF_UNIX, "/run/chrome/wayland-0"}; if (connect(s, (void *)&a, sizeof a)) { perror("connect"); return 1; }
   S(1, 1, 2); events(1000); for (int i = 0; i < 3; i++) if (!g[i].name) { printf("no %s\n", want[i]); return 1; }
   void *l = dlopen("libgbm.so.1", RTLD_NOW); void *(*cd)(int) = dlsym(l, "gbm_create_device"), *(*bc)(void *, uint32_t, uint32_t, uint32_t, uint32_t) = dlsym(l, "gbm_bo_create");
   uint32_t (*st)(void *, int) = dlsym(l, "gbm_bo_get_stride_for_plane"), (*of)(void *, int) = dlsym(l, "gbm_bo_get_offset"); int (*bfd)(void *) = dlsym(l, "gbm_bo_get_fd");
   int w = 720, h = 1280, nv = c > 2; void *b = bc(cd(open("/dev/dri/renderD128", O_RDWR)), w, h, nv ? 0x3231564e : 0x37393939, 1 << 5 | (nv ? 1 << 13 | 1 : 1 << 11)); if (!b) { puts("no buffer"); return 1; }
   int fd = bfd(b); size_t len = lseek(fd, 0, SEEK_END); uint8_t *m = mmap(0, len, 3, MAP_SHARED, fd, 0); static const uint8_t bar[6][3] = {{235, 128, 128}, {210, 146, 16}, {145, 34, 54}, {81, 240, 90}, {41, 110, 240}, {16, 128, 128}}; /* Y V U; NV12 has U first */
   for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { const uint8_t *k = bar[y * 6 / h]; m[of(b, 0) + y * st(b, 0) + x] = k[0]; if (nv) { uint8_t *q = m + of(b, 1) + y / 2 * st(b, 1) + (x & ~1); q[0] = k[2]; q[1] = k[1]; continue; } m[of(b, 1) + y / 2 * st(b, 1) + x / 2] = k[1]; m[of(b, 2) + y / 2 * st(b, 2) + x / 2] = k[2]; }
   comp = bind_(0, 3); xdg = bind_(1, 1); dmabuf = bind_(2, 3); surf = ++next; S(comp, 0, surf); xsurf = ++next; S(xdg, 2, xsurf, surf); top = ++next; S(xsurf, 1, top); send_(surf, 6, 0, 0, -1); for (int i = 0; i < 20 && !conf; i++) events(100);
   uint32_t par = ++next, buf; S(dmabuf, 1, par); for (int i = 0; i < 3 - nv; i++) { uint32_t q[] = {i, of(b, i), st(b, i), 0, 0}; send_(par, 1, q, sizeof q, fd); } buf = ++next; S(par, 3, buf, w, h, nv ? 0x3231564e : 0x32315659, 0); events(200); if (err) return 1;
   time_t end = time(0) + (c > 1 ? atoi(v[1]) : 5); int n = 0; while (time(0) < end && !err && !closed) { S(surf, 1, buf, 0, 0); S(surf, 2, 0, 0, w, h); send_(surf, 6, 0, 0, -1); n++; events(33); usleep(33000); }
   printf("%d frames%s\n", n, err ? ", error" : closed ? ", closed" : ""); return err;
}
