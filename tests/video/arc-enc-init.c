/* The only program in a small VM with Android's kernel under ChromeOS's crosvm: encode with the kernel's video device, with buffers
 * that ChromeOS makes (virtio-gpu "cross domain"), as Android does. See arc-enc-test.sh.
 * /dev/vda: raw NV12; /dev/vdb: the result, u32 length first, from byte 512 on. Kernel command line: enc=WxH,PICTURES,BITRATE,KEY_AT,RAISE_AT */
#define _GNU_SOURCE
#include <drm/virtgpu_drm.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define NB 4
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static void end(void) { fflush(stdout); sync(); usleep(200000); reboot(RB_AUTOBOOT); for (;;) pause(); }
static void die(const char *f, ...) { va_list a; int e = errno; va_start(a, f); printf("FAIL "); vprintf(f, a); printf(": %s\n", strerror(e)); end(); }
#define X(fd, req, arg) do { if (ioctl(fd, req, arg)) die(#req); } while (0)

/* Buffers from the host, like minigbm's cross_domain.c */
struct hdr { uint8_t cmd, ring_idx; uint16_t size; uint32_t pad; };
struct reqs { uint32_t strides[4], offsets[4]; uint64_t modifier, size; uint32_t blob_id, map_info; int32_t memory, device; };
static int drm; static struct reqs *ring; static uint32_t ring_bo;
static void submit(void *cmd, uint32_t n, int wait) {
   struct drm_virtgpu_execbuffer e = {.flags = VIRTGPU_EXECBUF_RING_IDX, .size = n, .command = (uintptr_t)cmd, .fence_fd = -1, .bo_handles = (uintptr_t)&ring_bo, .num_bo_handles = wait}; X(drm, DRM_IOCTL_VIRTGPU_EXECBUFFER, &e);
   if (wait) { struct drm_virtgpu_3d_wait w = {.handle = ring_bo}; while (ioctl(drm, DRM_IOCTL_VIRTGPU_WAIT, &w)) if (errno != EAGAIN && errno != EBUSY) die("wait"); }
}
static void gpu_init(void) {
   drm = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC); if (drm < 0) die("virtio-gpu");
   struct drm_virtgpu_context_set_param p[] = {{VIRTGPU_CONTEXT_PARAM_CAPSET_ID, 5}, {VIRTGPU_CONTEXT_PARAM_NUM_RINGS, 2}}; struct drm_virtgpu_context_init c = {.num_params = 2, .ctx_set_params = (uintptr_t)p}; X(drm, DRM_IOCTL_VIRTGPU_CONTEXT_INIT, &c);
   struct drm_virtgpu_resource_create_blob b = {.size = 4096, .blob_mem = VIRTGPU_BLOB_MEM_GUEST, .blob_flags = VIRTGPU_BLOB_FLAG_USE_MAPPABLE}; X(drm, DRM_IOCTL_VIRTGPU_RESOURCE_CREATE_BLOB, &b); ring_bo = b.bo_handle;
   struct drm_virtgpu_map m = {.handle = ring_bo}; X(drm, DRM_IOCTL_VIRTGPU_MAP, &m); ring = mmap(0, 4096, 3, MAP_SHARED, drm, m.offset); if (ring == MAP_FAILED) die("ring");
   struct { struct hdr h; uint32_t ring, channel; } i = {{1, 0, 16}, b.res_handle, 0}; submit(&i, sizeof i, 0);
}
struct buf { int fd; uint8_t *map; size_t size; uint32_t off[2], stride[2]; int busy; };
static void alloc(struct buf *b, uint32_t w, uint32_t h, uint32_t fourcc, uint32_t flags) {
   struct { struct hdr h; uint32_t w, ht, format, flags; } q = {{2, 0, 24}, w, h, fourcc, flags}; memset(ring, 0, sizeof *ring); submit(&q, sizeof q, 1);
   struct reqs r = *ring; if (!r.size) die("the host has no %ux%u %.4s buffers", w, h, (char *)&fourcc);
   struct drm_virtgpu_resource_create_blob c = {.size = (r.size + 4095) & ~4095ull, .blob_mem = VIRTGPU_BLOB_MEM_HOST3D, .blob_flags = VIRTGPU_BLOB_FLAG_USE_MAPPABLE | VIRTGPU_BLOB_FLAG_USE_SHAREABLE | VIRTGPU_BLOB_FLAG_USE_CROSS_DEVICE, .blob_id = r.blob_id}; X(drm, DRM_IOCTL_VIRTGPU_RESOURCE_CREATE_BLOB, &c);
   struct drm_virtgpu_map m = {.handle = c.bo_handle}; X(drm, DRM_IOCTL_VIRTGPU_MAP, &m); b->map = mmap(0, c.size, 3, MAP_SHARED, drm, m.offset); if (b->map == MAP_FAILED) die("map a buffer");
   struct drm_prime_handle p = {.handle = c.bo_handle, .flags = DRM_CLOEXEC | DRM_RDWR}; X(drm, DRM_IOCTL_PRIME_HANDLE_TO_FD, &p); b->fd = p.fd; b->size = c.size;
   for (int k = 0; k < 2; k++) { b->off[k] = r.offsets[k]; b->stride[k] = r.strides[k]; }
}

/* V4L2 */
static int vd = -1;
static int ctrl(uint32_t id, int32_t v) { struct v4l2_ext_control c = {.id = id, .value = v}; struct v4l2_ext_controls cs = {.which = V4L2_CTRL_WHICH_CUR_VAL, .count = 1, .controls = &c}; int r = ioctl(vd, VIDIOC_S_EXT_CTRLS, &cs); if (r) printf("control %#x = %d: %s\n", id, v, strerror(errno)); return r; }
static void queue(int out, int i, struct buf *b, size_t used, int64_t us) {
   struct v4l2_plane p[2] = {{.bytesused = used, .length = b->size, .m.fd = b->fd}}; struct v4l2_buffer q = {.index = i, .type = out ? V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE : V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, .memory = V4L2_MEMORY_DMABUF, .m.planes = p, .length = 1};
   q.timestamp.tv_sec = us / 1000000; q.timestamp.tv_usec = us % 1000000; if (ioctl(vd, VIDIOC_QBUF, &q)) die("queue %s buffer %d", out ? "picture" : "output", i); b->busy = 1;
}
static int64_t stamp(int k) { return 7000000 + k * 33367ll; }

int main(void) {
   mkdir("/dev", 0755); mount("d", "/dev", "devtmpfs", 0, 0); mkdir("/proc", 0755); mount("p", "/proc", "proc", 0, 0); mkdir("/sys", 0755); mount("s", "/sys", "sysfs", 0, 0);
   int con = open("/dev/console", O_RDWR); if (con >= 0) { dup2(con, 0); dup2(con, 1); dup2(con, 2); }
   uint32_t w = 640, h = 360; int n = 90, rate = 4000000, key = -1, raise = -1; static char cl[4096]; int f = open("/proc/cmdline", O_RDONLY); (void)!read(f, cl, sizeof cl - 1); char *e = strstr(cl, "enc="); if (e) sscanf(e, "enc=%ux%u,%d,%d,%d,%d", &w, &h, &n, &rate, &key, &raise);
   gpu_init();
   for (int i = 0; i < 8 && vd < 0; i++) { char p[64], nm[64] = ""; snprintf(p, sizeof p, "/dev/video%d", i); int fd = open(p, O_RDWR | O_NONBLOCK); if (fd < 0) continue; struct v4l2_capability c; X(fd, VIDIOC_QUERYCAP, &c); struct v4l2_fmtdesc d = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE}; int r = ioctl(fd, VIDIOC_ENUM_FMT, &d); snprintf(nm, sizeof nm, "%s", c.card); printf("%s: %s %.4s\n", p, nm, r ? "none" : (char *)&d.pixelformat); if (!r && d.pixelformat == V4L2_PIX_FMT_H264) vd = fd; else close(fd); }
   if (vd < 0) { errno = ENODEV; die("no encoder"); }
   struct v4l2_format cf = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE}; cf.fmt.pix_mp.width = w; cf.fmt.pix_mp.height = h; cf.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_H264; cf.fmt.pix_mp.num_planes = 1; cf.fmt.pix_mp.plane_fmt[0].sizeimage = 2 << 20; X(vd, VIDIOC_S_FMT, &cf);
   static struct buf in[NB], out[NB + 1]; for (int i = 0; i < NB; i++) alloc(&in[i], w, h, 0x3231564e, 1 << 4 | 1 << 14);
   struct v4l2_format of = {.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE}; of.fmt.pix_mp.width = w; of.fmt.pix_mp.height = h; of.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_NV12; of.fmt.pix_mp.num_planes = 1; of.fmt.pix_mp.plane_fmt[0].bytesperline = in[0].stride[0]; of.fmt.pix_mp.plane_fmt[0].sizeimage = in[0].off[1] + in[0].stride[1] * h / 2; X(vd, VIDIOC_S_FMT, &of);
   X(vd, VIDIOC_G_FMT, &of); X(vd, VIDIOC_G_FMT, &cf);
   printf("buffer: planes at %u and %u, strides %u and %u; format %ux%u stride %u size %u; output %u\n", in[0].off[0], in[0].off[1], in[0].stride[0], in[0].stride[1], of.fmt.pix_mp.width, of.fmt.pix_mp.height, of.fmt.pix_mp.plane_fmt[0].bytesperline, of.fmt.pix_mp.plane_fmt[0].sizeimage, cf.fmt.pix_mp.plane_fmt[0].sizeimage);
   ctrl(V4L2_CID_MPEG_VIDEO_BITRATE_MODE, V4L2_MPEG_VIDEO_BITRATE_MODE_CBR); ctrl(V4L2_CID_MPEG_VIDEO_BITRATE, rate); ctrl(V4L2_CID_MPEG_VIDEO_H264_PROFILE, V4L2_MPEG_VIDEO_H264_PROFILE_MAIN); ctrl(V4L2_CID_MPEG_VIDEO_H264_LEVEL, V4L2_MPEG_VIDEO_H264_LEVEL_4_0); ctrl(V4L2_CID_MPEG_VIDEO_PREPEND_SPSPPS_TO_IDR, 1);
   struct v4l2_streamparm sp = {.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE}; sp.parm.output.timeperframe.numerator = 1; sp.parm.output.timeperframe.denominator = 30; if (ioctl(vd, VIDIOC_S_PARM, &sp)) printf("frame rate: %s\n", strerror(errno));
   uint32_t osize = cf.fmt.pix_mp.plane_fmt[0].sizeimage; for (int i = 0; i <= NB; i++) alloc(&out[i], osize, 1, 0x20203852, 1 << 4 | 1 << 14);
   for (int o = 0; o < 2; o++) { struct v4l2_requestbuffers r = {.count = o ? NB : NB + 1, .type = o ? V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE : V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, .memory = V4L2_MEMORY_DMABUF}; X(vd, VIDIOC_REQBUFS, &r); if (r.count < (o ? NB : NB + 1)) die("only %u buffers", r.count); }
   for (int i = 0; i <= NB; i++) queue(0, i, &out[i], 0, 0);
   int t = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE; X(vd, VIDIOC_STREAMON, &t); t = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE; X(vd, VIDIOC_STREAMON, &t);
   int src = open("/dev/vda", O_RDONLY), dst = open("/dev/vdb", O_RDWR); if (src < 0 || dst < 0) die("disks"); size_t one = w * h * 3 / 2; uint8_t *raw = malloc(one * n); for (size_t p = 0; p < one * n;) { ssize_t r = pread(src, raw + p, one * n - p, p); if (r <= 0) die("read"); p += r; }
   int fed = 0, came = 0, keys = 0, last = 0; uint32_t total = 0; double t0 = now(), copy = 0, sent[4096], lat = 0; if (n > 4096) die("too many");
   while (!last) {
      for (int i = 0; i < NB && fed < n; i++) if (!in[i].busy) {
         double c0 = now(); const uint8_t *s = raw + one * fed; for (int k = 0; k < 2; k++) for (uint32_t y = 0; y < h >> k; y++, s += w) memcpy(in[i].map + in[i].off[k] + y * in[i].stride[k], s, w);
         sent[fed] = now(); copy += sent[fed] - c0; if (fed < 8 || fed == n - 1) printf("copy %d: %.1f ms\n", fed, (sent[fed] - c0) * 1e3);
         if (fed == key) ctrl(V4L2_CID_MPEG_VIDEO_FORCE_KEY_FRAME, 1); if (fed == raise) ctrl(V4L2_CID_MPEG_VIDEO_BITRATE, rate * 4);
         queue(1, i, &in[i], of.fmt.pix_mp.plane_fmt[0].sizeimage, stamp(fed));
         if (++fed == n) { struct v4l2_encoder_cmd c = {.cmd = V4L2_ENC_CMD_STOP}; X(vd, VIDIOC_ENCODER_CMD, &c); }
      }
      struct pollfd p = {vd, POLLIN | POLLOUT}; if (poll(&p, 1, 8000) <= 0) { errno = ETIMEDOUT; die("stuck: %d in, %d out", fed, came); }
      for (int o = 0; o < 2; o++) for (;;) {
         struct v4l2_plane pl[2] = {0}; struct v4l2_buffer q = {.type = o ? V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE : V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, .memory = V4L2_MEMORY_DMABUF, .m.planes = pl, .length = 1}; if (ioctl(vd, VIDIOC_DQBUF, &q)) { if (errno == EAGAIN || errno == EPIPE) break; die("dequeue"); }
         if (q.flags & V4L2_BUF_FLAG_ERROR) die("%s buffer with an error", o ? "picture" : "output");
         if (o) { in[q.index].busy = 0; continue; }
         if (pl[0].bytesused) {
            int64_t us = q.timestamp.tv_sec * 1000000ll + q.timestamp.tv_usec; if (us != stamp(came)) { printf("FAIL picture %d has timestamp %lld\n", came, (long long)us); end(); }
            lat += now() - sent[came]; keys += !!(q.flags & V4L2_BUF_FLAG_KEYFRAME); if (pwrite(dst, out[q.index].map, pl[0].bytesused, 512 + total) != pl[0].bytesused) die("write"); total += pl[0].bytesused; came++;
         }
         if (q.flags & V4L2_BUF_FLAG_LAST) { last = 1; break; }
         queue(0, q.index, &out[q.index], 0, 0);
      }
   }
   double dt = now() - t0; (void)!pwrite(dst, &total, 4, 0); fsync(dst); printf("%s %d of %d pictures, %d key, %.0f per second, %.1f ms each, %.1f of them copying in, %.1f ms from in to out, %u bytes\n", came == n ? "DONE" : "FAIL", came, n, keys, n / dt, dt / n * 1e3, copy / n * 1e3, lat / n * 1e3, total); end();
}
