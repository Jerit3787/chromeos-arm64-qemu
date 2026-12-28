/* Decode through libvda.so the way crosvm does and print each picture's size and hash.
 * vda-test LIB h264|vp9|hevc FILE.pkt [-gbm] [-gl] [-seek N] [-buffers N] [-stale WxH] [-sandbox]
 *   FILE.pkt: access units, each after its length (u32); -gbm: buffers from minigbm (virtio-gpu) instead of
 *   udmabuf; -gl: sample the picture's planes in OpenGL and hash the result; -seek N: reset after N units and start over
 *   -stale WxH: answer the first request for buffers with some of this size, as Android does with those it made before it
 *   knew the video's size, and only give the right ones 200 ms later. No picture may be lost and there may be no error.
 *   With NEVER=1 the right ones never come: then the old ones are used after 0.5 s ("unknown buffer"), or error 2 after 3 s if too small.
 *   -sandbox: only allow the system calls that crosvm allows its video device
 * vda-test -hash WxH FILE.nv12: hash raw pictures, to compare with. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "libvda_decode.h"

static uint64_t hash(uint64_t h, const uint8_t *p, size_t n) { while (n--) h = (h ^ *p++) * 0x100000001b3ull; return h; }
#define HASH0 0xcbf29ce484222325ull
#ifdef __linux__
#include <dlfcn.h>
#include <linux/dma-buf.h>
#include <linux/udmabuf.h>
#include <sys/ioctl.h>
#include "gl-read.h"
#include "sandbox.h"
static struct { int used, fd, out; int32_t id; uint8_t *map; size_t size; video_frame_plane_t p[2]; } B[64];
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static void die(const char *s) { perror(s); exit(1); }
int main(int argc, char **argv) {
   if (argc < 4) return 2;
   int gbm = 0, gl = 0, seek = 0, want = 0; unsigned sw = 0, sh = 0; for (int i = 4; i < argc; i++) { if (!strcmp(argv[i], "-gbm")) gbm = 1; if (!strcmp(argv[i], "-gl")) gl = 1; if (!strcmp(argv[i], "-seek")) seek = atoi(argv[++i]); if (!strcmp(argv[i], "-buffers")) want = atoi(argv[++i]); if (!strcmp(argv[i], "-stale")) sscanf(argv[++i], "%ux%u", &sw, &sh); }
   void *l = dlopen(argv[1], RTLD_NOW); if (!l) { puts(dlerror()); return 1; }
#undef F
#define F(ret, name, ...) ret (*name)(__VA_ARGS__) = dlsym(l, #name); if (!name) die(#name)
   F(void *, initialize, vda_impl_type_t); F(const vda_capabilities_t *, get_vda_capabilities, void *); F(vda_session_info_t *, init_decode_session, void *, vda_profile_t);
   F(void, close_decode_session, void *, vda_session_info_t *); F(vda_result_t, vda_decode, void *, int32_t, int, uint32_t, uint32_t); F(vda_result_t, vda_set_output_buffer_count, void *, size_t);
   F(vda_result_t, vda_use_output_buffer, void *, int32_t, vda_pixel_format_t, int, size_t, video_frame_plane_t *, uint64_t); F(vda_result_t, vda_reuse_output_buffer, void *, int32_t);
   F(vda_result_t, vda_flush, void *); F(vda_result_t, vda_reset, void *); F(void, deinitialize, void *); F(void *, initialize_encode, int);
   static char out[1 << 16]; setvbuf(stdout, out, _IOFBF, sizeof out); /* or printf() calls fstat() in the sandbox */
   for (int i = 4; i < argc; i++) if (!strcmp(argv[i], "-sandbox") && enter_sandbox()) die("sandbox");
   void *im = initialize(GAVDA); if (!im) { puts("initialize failed"); return 1; }
   fprintf(stderr, "%zu input formats\n", get_vda_capabilities(im)->num_input_formats);
   vda_session_info_t *s = init_decode_session(im, !strcmp(argv[2], "vp9") ? VP9PROFILE_PROFILE0 : !strcmp(argv[2], "hevc") ? HEVCPROFILE_MAIN : H264PROFILE_BASELINE);
   if (!s) { puts("no session"); return 1; }
   int ev = dup(s->event_pipe_fd), drm = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC), udma = open("/dev/udmabuf", O_RDWR);
   void *g = gbm ? dlopen("libgbm.so.1", RTLD_NOW) : NULL, *gd = NULL; if (gbm && !g) { puts(dlerror()); return 1; }
   void *(*gcreate)(int) = g ? dlsym(g, "gbm_create_device") : 0; void *(*bcreate)(void *, uint32_t, uint32_t, uint32_t, uint32_t) = g ? dlsym(g, "gbm_bo_create") : 0;
   int (*bfd)(void *) = g ? dlsym(g, "gbm_bo_get_fd") : 0; uint32_t (*bstride)(void *, int) = g ? dlsym(g, "gbm_bo_get_stride_for_plane") : 0, (*boff)(void *, int) = g ? dlsym(g, "gbm_bo_get_offset") : 0;
   if (g) gd = gcreate(drm);
   int f = open(argv[3], O_RDONLY); off_t n = lseek(f, 0, SEEK_END); uint8_t *d = mmap(0, n, PROT_READ, MAP_PRIVATE, f, 0); if (d == MAP_FAILED) die(argv[3]);
   off_t pos = 0; int k = 0, units = 0, pending = 0, flushed = 0, next_id = 1, count = 0, resetting = 0; double t0 = now(), tmax = 0, tlast = 0; uint32_t W = 0, H = 0;
   while (!flushed) {
      while (!resetting && pos < n && pending < 8) {
         uint32_t len; memcpy(&len, d + pos, 4); int m = memfd_create("in", MFD_CLOEXEC); if (m < 0 || ftruncate(m, len + 100) || pwrite(m, d + pos + 4, len, 100) != len) die("memfd");
         if (vda_decode(s->ctx, k++, m, 100, len)) die("decode"); pending++; units++; pos += 4 + len;
         if (seek && units == seek) { if (vda_reset(s->ctx)) die("reset"); resetting = 1; seek = 0; } else if (pos >= n) vda_flush(s->ctx);
      }
      struct pollfd p = {ev, POLLIN}; if (poll(&p, 1, 15000) <= 0) { printf("stuck: %d units, %d pending, %d pictures\n", units, pending, count); return 1; }
      vda_event_t e; if (read(ev, &e, sizeof e) != sizeof e) die("event");
      switch (e.event_type) {
      case PROVIDE_PICTURE_BUFFERS: {
         provide_picture_buffers_event_data_t *q = &e.event_data.provide_picture_buffers; W = q->visible_rect_right; H = q->visible_rect_bottom; int nb = want ? want : q->min_num_buffers + 2;
         fprintf(stderr, "buffers: %dx%d, visible %ux%u\n", q->width, q->height, W, H); 
         if (sw) { vda_set_output_buffer_count(s->ctx, nb);
            for (int i = 0; i < 3; i++) { size_t sz = (sw * sh * 3 / 2 + 4095) & ~4095ul; int m = memfd_create("s", MFD_ALLOW_SEALING); if (ftruncate(m, sz) || fcntl(m, F_ADD_SEALS, F_SEAL_SHRINK)) die("seal"); struct udmabuf_create uc = {m, UDMABUF_FLAGS_CLOEXEC, 0, sz};
               video_frame_plane_t sp[2] = {{0, sw}, {sw * sh, sw}}; int bf = ioctl(udma, UDMABUF_CREATE, &uc); close(m); if (bf < 0 || vda_use_output_buffer(s->ctx, 1000 + i, NV12, bf, 2, sp, 0)) die("stale buffer"); }
            sw = 0; if (getenv("NEVER")) break; poll(NULL, 0, 200); }
         vda_set_output_buffer_count(s->ctx, nb);
         for (int i = 0; i < 64; i++) if (B[i].used) { munmap(B[i].map, B[i].size); close(B[i].fd); B[i].used = 0; }
         for (int i = 0; i < nb; i++) {
            uint32_t w = q->width, h = q->height; B[i].used = 1; B[i].id = next_id++;
            if (g) { void *bo = bcreate(gd, w, h, 0x3231564e, strtoul(getenv("GBM") ?: "0x20", 0, 0)); if (!bo) die("gbm_bo_create"); B[i].fd = bfd(bo); for (int c = 0; c < 2; c++) B[i].p[c] = (video_frame_plane_t){boff(bo, c), bstride(bo, c)}; }
            else { uint32_t st = w + 64; size_t sz = (st * h * 3 / 2 + 4095) & ~4095ul; int m = memfd_create("b", MFD_ALLOW_SEALING); if (ftruncate(m, sz) || fcntl(m, F_ADD_SEALS, F_SEAL_SHRINK)) die("seal"); struct udmabuf_create uc = {m, UDMABUF_FLAGS_CLOEXEC, 0, sz}; B[i].fd = ioctl(udma, UDMABUF_CREATE, &uc); close(m); B[i].p[0] = (video_frame_plane_t){0, st}; B[i].p[1] = (video_frame_plane_t){st * h, st}; }
            if (B[i].fd < 0) die("buffer"); B[i].size = lseek(B[i].fd, 0, SEEK_END); B[i].map = mmap(0, B[i].size, 3, MAP_SHARED, B[i].fd, 0); if (B[i].map == MAP_FAILED) die("mmap");
            if (!i) fprintf(stderr, "size %zu, planes %d+%d %d+%d\n", B[i].size, B[i].p[0].offset, B[i].p[0].stride, B[i].p[1].offset, B[i].p[1].stride);
            if (vda_use_output_buffer(s->ctx, B[i].id, NV12, dup(B[i].fd), 2, B[i].p, 0)) die("use");
         } break; }
      case PICTURE_READY: {
         int i = 0; while (i < 64 && !(B[i].used && B[i].id == e.event_data.picture_ready.picture_buffer_id)) i++; if (i == 64) { puts("unknown buffer"); return 1; }
         double t = now(); if (count && t - tlast > tmax) tmax = t - tlast; tlast = t;
         struct dma_buf_sync y = {DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ}; ioctl(B[i].fd, DMA_BUF_IOCTL_SYNC, &y); uint64_t h = HASH0;
         if (gl) { static uint8_t *t; if (!t) { gl_init(); t = malloc(8192 * 4096 * 4); } uint32_t W2 = (W + 1) / 2, H2 = (H + 1) / 2, o[2] = {B[i].p[0].offset, B[i].p[1].offset}, st[2] = {B[i].p[0].stride, B[i].p[1].stride};
            uint8_t *rgb = NULL; if (count == 5) { rgb = malloc(W * H * 4); gl_read(B[i].fd, 0x3231564e, W, H, 2, o, st, rgb); double er = gl_rgb_error(rgb, W, H, B[i].map + o[0], st[0], B[i].map + o[1], B[i].map + o[1] + 1, st[1], 2); fprintf(stderr, "as one image: average error %.2f of 255%s\n", er, er < 4 ? "" : " WRONG"); for (uint32_t k = 0; k < 3; k++) { uint32_t X = W / 4 * (k + 1), Y = H / 2; fprintf(stderr, "  got %d %d %d %d for yuv %d %d %d\n", rgb[(Y * W + X) * 4], rgb[(Y * W + X) * 4 + 1], rgb[(Y * W + X) * 4 + 2], rgb[(Y * W + X) * 4 + 3], B[i].map[o[0] + Y * st[0] + X], B[i].map[o[1] + Y / 2 * st[1] + (X & ~1)], B[i].map[o[1] + Y / 2 * st[1] + (X | 1)]); } free(rgb); if (er >= 4) puts("wrong colours"); }
            gl_read(B[i].fd, 0x20203852, W, H, 1, o, st, t); for (uint32_t k = 0; k < W * H; k++) h = hash(h, t + 4 * k, 1);
            gl_read(B[i].fd, 0x38385247, W2, H2, 1, o + 1, st + 1, t); for (uint32_t k = 0; k < W2 * H2; k++) h = hash(h, t + 4 * k, 2); }
         else if (!getenv("NOHASH")) for (int c = 0; c < 2; c++) for (uint32_t r = 0; r < (c ? (H + 1) / 2 : H); r++) h = hash(h, B[i].map + B[i].p[c].offset + (size_t)r * B[i].p[c].stride, c ? (W + 1) & ~1u : W);
         printf("%ux%u %016llx\n", W, H, (unsigned long long)h); count++; vda_reuse_output_buffer(s->ctx, B[i].id); break; }
      case NOTIFY_END_OF_BITSTREAM_BUFFER: pending--; break;
      case NOTIFY_ERROR: printf("error %d\n", e.event_data.result); return 1;
      case RESET_RESPONSE: resetting = 0; pos = 0; pending = 0; printf("reset\n"); break;
      case FLUSH_RESPONSE: flushed = 1; break;
      default: printf("event %d\n", e.event_type); return 1;
      }
   }
   fprintf(stderr, "%d units, %d pictures, %.0f per second, longest wait %.0f ms\n", units, count, count / (now() - t0), tmax * 1e3);
   close_decode_session(im, s);
   /* crosvm, like this test, still holds a copy of the event pipe; the service has to notice the end of the session all the same. */
   struct pollfd end = {ev, POLLIN}; char rest[256]; int closed = 0;
   while (!closed && poll(&end, 1, 3000) > 0) closed = read(ev, rest, sizeof rest) <= 0;
   if (!closed) { puts("the service didn't close the session"); return 1; }
   deinitialize(im); return pending != 0;
}
#else
int main(int argc, char **argv) { unsigned w, h; if (argc < 4 || sscanf(argv[2], "%ux%u", &w, &h) != 2) return 2; size_t n = w * h + (size_t)((w + 1) & ~1u) * ((h + 1) / 2); uint8_t *b = malloc(n);
   FILE *f = !strcmp(argv[3], "-") ? stdin : fopen(argv[3], "rb"); while (fread(b, 1, n, f) == n) printf("%ux%u %016llx\n", w, h, (unsigned long long)hash(HASH0, b, n)); return 0; }
#endif
