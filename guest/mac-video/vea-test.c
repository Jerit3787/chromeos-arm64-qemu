/* Encode through libvda.so the way crosvm does.
 * vea-test LIB WxH IN.nv12 OUT.h264 [-gbm] [-sandbox] [-one] [-key N] [-rate BITS] [-raise N BITS] [-buffers N] [-slow] [-quit N] [-twice]
 *   -gbm: pictures in buffers from minigbm (virtio-gpu) instead of udmabuf; -sandbox: only the system calls that crosvm allows its video device
 *   -one: give the next picture only when the last one has come out; -key N: ask for a key frame at picture N
 *   -raise N BITS: another bit rate from picture N on; -buffers N: that many output buffers; -slow: give them back late
 *   -quit N: close the session after N pictures, in the middle of the work; -twice: encode another second after the flush
 * Every picture has to come out once, in order and with its timestamp. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <linux/udmabuf.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "libvda_encode.h"
#include "sandbox.h"

#define NIN 4
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static void die(const char *s) { perror(s); exit(1); }
struct buf { int fd; uint8_t *map; size_t size; video_frame_plane_t p[2]; int32_t id; int busy; double t; };
static int udma = -1; static void *gd, *(*bcreate)(void *, uint32_t, uint32_t, uint32_t, uint32_t); static int (*bfd)(void *); static uint32_t (*bstride)(void *, int), (*boff)(void *, int);
static void map(struct buf *b) { if (b->fd < 0) die("buffer"); b->size = lseek(b->fd, 0, SEEK_END); b->map = mmap(0, b->size, 3, MAP_SHARED, b->fd, 0); if (b->map == MAP_FAILED) die("mmap"); }
static void mem(struct buf *b, size_t n) {
   n = (n + 4095) & ~4095ul; int m = memfd_create("b", MFD_ALLOW_SEALING); if (ftruncate(m, n) || fcntl(m, F_ADD_SEALS, F_SEAL_SHRINK)) die("seal");
   struct udmabuf_create uc = {m, UDMABUF_FLAGS_CLOEXEC, 0, n}; b->fd = ioctl(udma, UDMABUF_CREATE, &uc); close(m); map(b);
}
static int64_t stamp(int k) { return 5000000000ll + k * 33366667ll; }

int main(int argc, char **argv) {
   uint32_t w, h, rate = 4000000, raise = 0; int gbm = 0, one = 0, key = -1, raise_at = -1, nout = 5, slow = 0, sandbox = 0, quit = -1, twice = 0;
   if (argc < 5 || sscanf(argv[2], "%ux%u", &w, &h) != 2) return 2;
   void *l = dlopen(argv[1], RTLD_NOW); if (!l) { puts(dlerror()); return 1; }
   static char so[1 << 16]; setvbuf(stdout, so, _IOFBF, sizeof so); /* or printf() calls fstat() in the sandbox */
   for (int i = 5; i < argc; i++) {
#define O(s) !strcmp(argv[i], s)
      if (O("-gbm")) gbm = 1; else if (O("-one")) one = 1; else if (O("-slow")) slow = 1; else if (O("-twice")) twice = 1; else if (O("-key")) key = atoi(argv[++i]); else if (O("-rate")) rate = atoi(argv[++i]);
      else if (O("-buffers")) nout = atoi(argv[++i]); else if (O("-quit")) quit = atoi(argv[++i]); else if (O("-raise")) { raise_at = atoi(argv[++i]); raise = atoi(argv[++i]); }
      else if (O("-sandbox")) sandbox = 1; else return 2;
   }
   if (gbm) { void *g = dlopen("libgbm.so.1", RTLD_NOW); if (!g) { puts(dlerror()); return 1; } void *(*gcreate)(int) = dlsym(g, "gbm_create_device"); bcreate = dlsym(g, "gbm_bo_create"); bfd = dlsym(g, "gbm_bo_get_fd"); bstride = dlsym(g, "gbm_bo_get_stride_for_plane"); boff = dlsym(g, "gbm_bo_get_offset"); gd = gcreate(open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC)); }
   if (sandbox && enter_sandbox()) die("sandbox");
#define F(ret, name, ...) ret (*name)(__VA_ARGS__) = dlsym(l, #name); if (!name) die(#name)
   F(void *, initialize_encode, vea_impl_type_t); F(void, deinitialize_encode, void *); F(const vea_capabilities_t *, get_vea_capabilities, void *); F(vea_session_info_t *, init_encode_session, void *, vea_config_t *);
   F(void, close_encode_session, void *, vea_session_info_t *); F(int, vea_encode, void *, int32_t, int, size_t, video_frame_plane_t *, int64_t, uint8_t); F(int, vea_use_output_buffer, void *, int32_t, int, uint32_t, uint32_t);
   F(int, vea_request_encoding_params_change, void *, vea_bitrate_t, uint32_t); F(int, vea_flush, void *);
   void *im = initialize_encode(GAVEA); if (!im) { puts("initialize_encode failed"); return 1; }
   const vea_capabilities_t *c = get_vea_capabilities(im); int nv12 = 0; for (size_t i = 0; i < c->num_input_formats; i++) nv12 |= c->input_formats[i] == NV12;
   if (!nv12 || !c->num_output_formats) { puts("no NV12 or no profiles"); return 1; }
   vea_config_t bad = {NV12, 641, 360, H264PROFILE_BASELINE, {VBR, rate, 0}, 30, 1}; if (init_encode_session(im, &bad)) { puts("took an odd size"); return 1; }
   bad.input_visible_width = 640; bad.output_profile = VP9PROFILE_PROFILE0; if (init_encode_session(im, &bad)) { puts("took VP9"); return 1; }
   vea_config_t cfg = {NV12, w, h, H264PROFILE_BASELINE, {VBR, rate, rate}, 30, 1}; vea_session_info_t *s = init_encode_session(im, &cfg); if (!s) { puts("no session"); return 1; }
   int ev = dup(s->event_pipe_fd); udma = open("/dev/udmabuf", O_RDWR | O_CLOEXEC);
   int f = open(argv[3], O_RDONLY), o = open(argv[4], O_RDWR | O_CREAT | O_TRUNC, 0644); size_t one_n = w * h * 3 / 2; int n = lseek(f, 0, SEEK_END) / one_n; uint8_t *d = mmap(0, n * one_n, PROT_READ, MAP_PRIVATE, f, 0); if (d == MAP_FAILED || !n) die(argv[3]);
   static struct buf in[NIN], out[32]; int32_t next = 1; int fed = 0, goal = twice ? n / 2 : n, came = 0, flushed = 0, started = 0, taken = 0, waiting[32], nw = 0; uint32_t osize = 0; double t0 = now(), lat = 0, worst = 0, sent[4096]; if (n > 4096) return 2;
   for (; twice >= 0; twice--, goal = n, flushed = 0) while (!flushed) {
      for (int i = 0; started && i < NIN && fed < goal; i++) {
         if (in[i].busy || (one && fed > came)) continue;
         struct buf *b = &in[i]; uint8_t *src = d + fed * one_n; struct dma_buf_sync y = {DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE}; ioctl(b->fd, DMA_BUF_IOCTL_SYNC, &y);
         for (int k = 0; k < 2; k++) for (uint32_t r = 0; r < h >> k; r++, src += w) memcpy(b->map + b->p[k].offset + (size_t)r * b->p[k].stride, src, w);
         y.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE; ioctl(b->fd, DMA_BUF_IOCTL_SYNC, &y);
         if (fed == raise_at && vea_request_encoding_params_change(s->ctx, (vea_bitrate_t){VBR, raise, 0}, 30)) die("change");
         b->busy = 1; b->id = next++; sent[fed] = now(); if (vea_encode(s->ctx, b->id, dup(b->fd), 2, b->p, stamp(fed), fed == key)) die("encode");
         if (++fed == goal && vea_flush(s->ctx)) die("flush");
      }
      if (quit >= 0 && came >= quit) break;
      struct pollfd p = {ev, POLLIN}; if (poll(&p, 1, 10000) <= 0) { printf("stuck: %d of %d in, %d taken, %d out\n", fed, goal, taken, came); return 1; }
      vea_event_t e; if (read(ev, &e, sizeof e) != sizeof e) die("event");
      switch (e.event_type) {
      case REQUIRE_INPUT_BUFFERS: {
         vea_require_input_buffers_event_data_t *q = &e.event_data.require_input_buffers; osize = q->output_buffer_size; fprintf(stderr, "%u buffers of %ux%u, output %u\n", q->input_count, q->input_frame_width, q->input_frame_height, osize);
         if (started++ || q->input_count > NIN || q->input_frame_width < w || q->input_frame_height < h || osize < 1000) { puts("bad request for buffers"); return 1; }
         for (int i = 0; i < NIN; i++) { struct buf *b = &in[i];
            if (gbm) { void *bo = bcreate(gd, w, h, 0x3231564e, 0x20); if (!bo) die("gbm_bo_create"); b->fd = bfd(bo); for (int k = 0; k < 2; k++) b->p[k] = (video_frame_plane_t){boff(bo, k), bstride(bo, k)}; map(b); }
            else { uint32_t st = w + 64; b->p[0] = (video_frame_plane_t){4096, st}; b->p[1] = (video_frame_plane_t){4096 + st * h, st}; mem(b, 4096 + st * h * 3 / 2); } }
         for (int i = 0; i < nout; i++) { mem(&out[i], osize + 256); out[i].id = next++; if (vea_use_output_buffer(s->ctx, out[i].id, dup(out[i].fd), 256, osize)) die("use"); }
         break; }
      case PROCESSED_INPUT_BUFFER: { int i = 0; while (i < NIN && !(in[i].busy && in[i].id == e.event_data.processed_input_buffer_id)) i++; if (i == NIN) { puts("unknown input buffer"); return 1; } memset(in[i].map, 0x55, in[i].size); in[i].busy = 0; taken++; break; }
      case PROCESSED_OUTPUT_BUFFER: {
         vea_processed_output_buffer_event_data_t *q = &e.event_data.processed_output_buffer; int i = 0; while (i < nout && out[i].id != q->output_buffer_id) i++; if (i == nout) { puts("unknown output buffer"); return 1; }
         if (q->timestamp != stamp(came)) { printf("picture %d has timestamp %lld\n", came, (long long)q->timestamp); return 1; }
         if (!q->payload_size || q->payload_size > osize) { puts("bad size"); return 1; }
         double t = now() - sent[came]; lat += t; if (t > worst) worst = t;
         struct dma_buf_sync y = {DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ}; ioctl(out[i].fd, DMA_BUF_IOCTL_SYNC, &y);
         if (write(o, out[i].map + 256, q->payload_size) != q->payload_size) die("write"); printf("%d %d %u\n", came, q->key_frame, q->payload_size); came++;
         waiting[nw++] = i; if (slow && nw < nout && came < goal) break; if (slow) usleep(30000);
         for (int k = 0; k < nw; k++) { i = waiting[k]; memset(out[i].map, 0xaa, out[i].size); out[i].id = next++; if (vea_use_output_buffer(s->ctx, out[i].id, dup(out[i].fd), 256, osize)) die("use"); } nw = 0; break; }
      case VEA_FLUSH_RESPONSE: if (!e.event_data.flush_done || came != goal) { printf("flush response after %d of %d pictures\n", came, goal); return 1; } flushed = 1; break;
      case VEA_NOTIFY_ERROR: printf("error %d\n", e.event_data.error); return 1;
      default: printf("event %d\n", e.event_type); return 1;
      }
   }
   fprintf(stderr, "%d pictures, %.0f per second, %.1f ms each on average, %.1f at most\n", came, came / (now() - t0), lat / came * 1e3, worst * 1e3);
   close_encode_session(im, s);
   struct pollfd end = {ev, POLLIN}; char rest[256]; int closed = 0; while (!closed && poll(&end, 1, 3000) > 0) closed = read(ev, rest, sizeof rest) <= 0;
   if (!closed) { puts("the service didn't close the session"); return 1; }
   deinitialize_encode(im); fflush(stdout); return 0;
}
