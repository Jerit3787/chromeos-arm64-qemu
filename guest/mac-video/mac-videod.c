/* mac-videod: decodes video for crosvm (Android) with the Mac's hardware, through QEMU's mac-video-port.
 * libvda.so gets a socket per session from here over D-Bus; see local.h and mac-video-proto.h. One thread
 * does it all: decoding happens on the Mac, this only copies pictures to the buffers that crosvm gives. */
#define _GNU_SOURCE
#include "dbus_min.h"
#include "local.h"
#include "mac-video-proto.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#define MAX_BUFFERS 64
#define MAX_SENT 4     /* access units at the decoder */
#define MAX_PICTURES 3 /* pictures waiting for a buffer before nothing more is decoded */
#define MIN_BUFFERS 4  /* asked of the client; pictures being reordered wait on the Mac, not in buffers */

struct buffer { int used, ours, fd; int32_t id; uint8_t *map; size_t size; uint32_t planes; video_frame_plane_t plane[2]; uint32_t handle; };
struct item { struct item *next; int kind; int32_t id; int fd; uint32_t off, len, w, h; uint8_t *data; };
enum { IN_DATA, IN_FLUSH, PIC, PIC_FLUSHED };
struct list { struct item *first, **last; int n; };
struct session {
   struct session *next; uint32_t id; int sock, drm, dead;
   struct buffer buf[MAX_BUFFERS]; uint32_t w, h; int waiting; /* for buffers of a new size */ double since; /* it has only had old ones */
   struct list in, out; int sent, resets, flushes; unsigned pictures; double busy;
};
static struct session *sessions; static int port = -1; static uint32_t caps, next_id = 1;

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static void put(struct list *l, struct item *i) { i->next = NULL; if (!l->first) l->last = &l->first; *l->last = i; l->last = &i->next; l->n++; }
static struct item *take(struct list *l) { struct item *i = l->first; if (i) { l->first = i->next; l->n--; } return i; }
static void free_item(struct item *i) { if (i->fd >= 0) close(i->fd); free(i->data); free(i); }
static struct item *new_item(int kind, int32_t id) { struct item *i = calloc(1, sizeof *i); if (!i) abort(); i->kind = kind; i->id = id; i->fd = -1; return i; }

static void port_io(int wr, void *p, size_t n) {
   for (uint8_t *b = p; n;) {
      ssize_t r = wr ? write(port, b, n) : read(port, b, n);
      if (r < 0 && errno == EINTR) continue;
      if (r <= 0) { syslog(LOG_ERR, "the port to the Mac is gone: %m"); exit(1); }
      b += r; n -= r;
   }
}
static void to_host(uint32_t type, struct session *s, int32_t arg, void *data, uint32_t len) {
   struct mvp_header h = {type, s->id, arg, len}; port_io(1, &h, sizeof h); if (len) port_io(1, data, len);
}
static void event(struct session *s, vda_event_t e) { if (send(s->sock, &e, sizeof e, MSG_NOSIGNAL) != sizeof e) s->dead = 1; }
static void event_id(struct session *s, vda_event_type_t t, int32_t v) { vda_event_t e = {.event_type = t}; e.event_data.bitstream_id = v; event(s, e); }

/* Buffers */

/* From drm/virtgpu_drm.h */
struct vg_info { uint32_t bo, res, size, stride; };
struct vg_box { uint32_t x, y, z, w, h, d; };
struct vg_xfer { uint32_t bo; struct vg_box box; uint32_t level, offset, stride, layer_stride; };
struct prime { uint32_t handle, flags; int32_t fd; };
#define PRIME_FD_TO_HANDLE _IOWR('d', 0x2e, struct prime)
#define GEM_CLOSE _IOW('d', 0x09, uint64_t)
#define VG_RESOURCE_INFO _IOWR('d', 0x45, struct vg_info)
#define VG_TRANSFER_TO_HOST _IOWR('d', 0x47, struct vg_xfer)

static void drop_buffer(struct session *s, struct buffer *b) {
   if (!b->used) return;
   if (b->map) munmap(b->map, b->size);
   if (b->handle) { uint64_t h = b->handle; ioctl(s->drm, GEM_CLOSE, &h); }
   close(b->fd); memset(b, 0, sizeof *b);
}
static struct buffer *find_buffer(struct session *s, int32_t id) { for (int i = 0; i < MAX_BUFFERS; i++) if (s->buf[i].used && s->buf[i].id == id) return &s->buf[i]; return NULL; }
static void add_buffer(struct session *s, const struct request *q, int fd) {
   struct buffer *b = find_buffer(s, q->id); if (b) drop_buffer(s, b); else for (int i = 0; i < MAX_BUFFERS && !b; i++) if (!s->buf[i].used) b = &s->buf[i];
   off_t size = lseek(fd, 0, SEEK_END);
   if (!b || size <= 0 || q->num_planes < 1 || q->num_planes > 2) { syslog(LOG_ERR, "bad output buffer"); close(fd); event_id(s, NOTIFY_ERROR, INVALID_ARGUMENT); return; }
   uint8_t *m = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
   if (m == MAP_FAILED) { syslog(LOG_ERR, "can't map an output buffer of %ld bytes: %m", (long)size); close(fd); event_id(s, NOTIFY_ERROR, PLATFORM_FAILURE); return; }
   *b = (struct buffer){1, 1, fd, q->id, m, size, q->num_planes, {q->planes[0], q->planes[1]}};
   struct prime p = {.fd = fd};
   if (s->drm >= 0 && !ioctl(s->drm, PRIME_FD_TO_HANDLE, &p)) {
      struct vg_info i = {p.handle}; if (!ioctl(s->drm, VG_RESOURCE_INFO, &i) && i.res) b->handle = p.handle;
   }
}
/* Planes of an NV12 buffer; false if a picture of this size doesn't fit. */
static int planes(struct buffer *b, uint32_t w, uint32_t h, uint8_t *p[2], uint32_t stride[2]) {
   uint32_t cw = (w + 1) & ~1u, ch = (h + 1) / 2; uint64_t off[2] = {(uint32_t)b->plane[0].offset, 0};
   stride[0] = b->plane[0].stride; stride[1] = b->planes > 1 ? b->plane[1].stride : b->plane[0].stride;
   off[1] = b->planes > 1 ? (uint32_t)b->plane[1].offset : off[0] + (uint64_t)stride[0] * ((h + 1) & ~1u);
   if (stride[0] < w || stride[1] < cw || !h || off[0] + (uint64_t)stride[0] * (h - 1) + w > b->size || off[1] + (uint64_t)stride[1] * (ch - 1) + cw > b->size) return 0;
   p[0] = b->map + off[0]; p[1] = b->map + off[1]; return 1;
}
/* 2: made for pictures of this size, 1: much bigger, 0: too small */
static int suits(struct buffer *b, uint32_t w, uint32_t h) {
   uint8_t *p[2]; uint32_t stride[2]; if (!planes(b, w, h, p, stride)) return 0;
   uint32_t rows = b->planes > 1 ? (uint32_t)(b->plane[1].offset - b->plane[0].offset) / stride[0] : h;
   return stride[0] < ((w + 15) & ~15u) + 256 && rows < ((h + 15) & ~15u) + 64 ? 2 : 1;
}
/* Fill the buffer from @src or, if that is NULL, straight from the port. */
static int fill(struct session *s, struct buffer *b, uint32_t w, uint32_t h, const uint8_t *src) {
   uint8_t *p[2]; uint32_t stride[2]; if (!planes(b, w, h, p, stride)) return 0;
   struct dma_buf_sync y = {DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE}; ioctl(b->fd, DMA_BUF_IOCTL_SYNC, &y);
   for (int k = 0; k < 2; k++) {
      size_t row = k ? (w + 1) & ~1u : w, rows = k ? (h + 1) / 2 : h;
      if (stride[k] == row) { row *= rows; rows = 1; }
      for (size_t i = 0; i < rows; i++, p[k] += stride[k]) if (src) { memcpy(p[k], src, row); src += row; } else port_io(0, p[k], row);
   }
   y.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE; ioctl(b->fd, DMA_BUF_IOCTL_SYNC, &y);
   /* The host GPU has its own copy of a virtio-gpu buffer. */
   if (b->handle) {
      struct vg_xfer x = {.bo = b->handle, .box = {.w = w, .h = h, .d = 1}};
      if (ioctl(s->drm, VG_TRANSFER_TO_HOST, &x)) syslog(LOG_WARNING, "transfer to host: %m");
   }
   return 1;
}

/* Sessions */

static void picture_ready(struct session *s, struct buffer *b, int32_t id, uint32_t w, uint32_t h) {
   vda_event_t e = {PICTURE_READY}; e.event_data.picture_ready = (picture_ready_event_data_t){b->id, id, 0, 0, w, h}; b->ours = 0; s->pictures++; event(s, e);
}
static struct buffer *buffer_for(struct session *s, uint32_t w, uint32_t h) {
   if (w != s->w || h != s->h) {
      vda_event_t e = {PROVIDE_PICTURE_BUFFERS}; /* sizes in whole macroblocks, as from other decoders */
      e.event_data.provide_picture_buffers = (provide_picture_buffers_event_data_t){MIN_BUFFERS, (w + 15) & ~15u, (h + 15) & ~15u, 0, 0, w, h};
      for (int i = 0; i < MAX_BUFFERS; i++) drop_buffer(s, &s->buf[i]);
      s->w = w; s->h = h; s->waiting = 1; s->since = 0; event(s, e);
      syslog(LOG_INFO, "session %u: %ux%u", s->id, w, h);
   }
   if (s->waiting) return NULL;
   struct buffer *big = NULL; int right = 0, old = 0;
   for (int i = 0; i < MAX_BUFFERS; i++) {
      struct buffer *b = &s->buf[i]; if (!b->used) continue;
      int k = suits(b, w, h); if (k == 2) { if (b->ours) return b; right = 1; } else if (b->ours) { old = 1; if (k && !big) big = b; }
   }
   if (right || !old) return NULL;
   /* Android makes buffers of a guessed size first, and may still send those after it was asked for new ones. The right ones follow. */
   double t = now(); if (!s->since) { s->since = t; syslog(LOG_INFO, "session %u: got buffers of another size, waiting for new ones", s->id); }
   if (big && t - s->since > 0.5) return big;
   if (!big && t - s->since > 3) { syslog(LOG_ERR, "session %u: a %ux%u picture doesn't fit in the buffers", s->id, w, h); s->waiting = 1; event_id(s, NOTIFY_ERROR, INVALID_ARGUMENT); }
   return NULL;
}
/* Do whatever can be done now. */
static void advance(struct session *s) {
   struct item *i;
   while ((i = s->out.first)) {
      if (i->kind == PIC_FLUSHED) event_id(s, FLUSH_RESPONSE, SUCCESS);
      else {
         struct buffer *b = buffer_for(s, i->w, i->h); if (!b) break;
         fill(s, b, i->w, i->h, i->data); picture_ready(s, b, i->id, i->w, i->h);
      }
      free_item(take(&s->out));
   }
   while (!s->resets && s->sent < MAX_SENT && s->out.n < MAX_PICTURES && (i = take(&s->in))) {
      if (i->kind == IN_FLUSH) to_host(MVP_FLUSH, s, 0, NULL, 0);
      else {
         off_t size = lseek(i->fd, 0, SEEK_END); uint8_t *m = MAP_FAILED;
         if (i->len && i->len <= MVP_MAX_DATA && (uint64_t)i->off + i->len <= (uint64_t)size) m = mmap(NULL, i->off + (size_t)i->len, PROT_READ, MAP_SHARED, i->fd, 0);
         if (m == MAP_FAILED) { if (i->len) syslog(LOG_ERR, "can't read %u bytes at %u of %ld: %m", i->len, i->off, (long)size); event_id(s, NOTIFY_END_OF_BITSTREAM_BUFFER, i->id); }
         else {
            struct dma_buf_sync y = {DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ}; ioctl(i->fd, DMA_BUF_IOCTL_SYNC, &y);
            to_host(MVP_DECODE, s, i->id, m + i->off, i->len); s->sent++;
            y.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ; ioctl(i->fd, DMA_BUF_IOCTL_SYNC, &y); munmap(m, i->off + (size_t)i->len);
         }
      }
      free_item(i);
   }
}
static void handle_request(struct session *s, const struct request *q, int fd) {
   struct item *i; struct buffer *b;
   switch (q->op) {
   case REQ_DECODE: if (fd < 0) break; i = new_item(IN_DATA, q->id); i->fd = fd; i->off = q->offset; i->len = q->size; put(&s->in, i); fd = -1; break;
   case REQ_SET_COUNT: for (int k = 0; k < MAX_BUFFERS; k++) drop_buffer(s, &s->buf[k]); s->waiting = 0; s->since = 0; break;
   case REQ_USE_BUFFER: if (fd >= 0) add_buffer(s, q, fd); fd = -1; break;
   case REQ_REUSE_BUFFER: if ((b = find_buffer(s, q->id))) b->ours = 1; break;
   case REQ_FLUSH: s->flushes++; put(&s->in, new_item(IN_FLUSH, 0)); break;
   case REQ_RESET:
      while ((i = take(&s->in))) { if (i->kind == IN_DATA) event_id(s, NOTIFY_END_OF_BITSTREAM_BUFFER, i->id); free_item(i); }
      while ((i = take(&s->out))) free_item(i);
      s->resets++; to_host(MVP_RESET, s, 0, NULL, 0); break;
   }
   if (fd >= 0) close(fd);
   advance(s);
}
static void read_socket(struct session *s) {
   struct request q; struct iovec v = {&q, sizeof q}; union { struct cmsghdr h; char b[CMSG_SPACE(4 * sizeof(int))]; } u;
   struct msghdr m = {.msg_iov = &v, .msg_iovlen = 1, .msg_control = &u, .msg_controllen = sizeof u};
   ssize_t n = recvmsg(s->sock, &m, MSG_CMSG_CLOEXEC | MSG_DONTWAIT); int fd = -1;
   if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
   if (n >= 0) for (struct cmsghdr *c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c)) if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS)
      for (size_t k = 0; k < (c->cmsg_len - CMSG_LEN(0)) / sizeof(int); k++) { int f; memcpy(&f, CMSG_DATA(c) + k * sizeof f, sizeof f); if (fd < 0) fd = f; else close(f); }
   if (n != sizeof q) { if (fd >= 0) close(fd); s->dead = 1; return; }
   handle_request(s, &q, fd);
}
static void read_port(void) {
   struct mvp_header h; port_io(0, &h, sizeof h); struct session *s = sessions; while (s && s->id != h.session) s = s->next;
   if (h.type == MVP_CAPS) { caps = h.arg; return; }
   if (h.type == MVP_PICTURE) {
      struct mvp_picture p; if (h.len < sizeof p || h.len > 1u << 28) { syslog(LOG_ERR, "bad message from the Mac"); exit(1); }
      port_io(0, &p, sizeof p); h.len -= sizeof p;
      if (h.len != (uint64_t)p.width * p.height + (uint64_t)((p.width + 1) & ~1u) * ((p.height + 1) / 2)) { syslog(LOG_ERR, "bad picture from the Mac"); exit(1); }
      if (s && !s->resets && !s->dead && !s->out.first) {
         struct buffer *b = buffer_for(s, p.width, p.height);
         if (b) { fill(s, b, p.width, p.height, NULL); picture_ready(s, b, h.arg, p.width, p.height); return; }
      }
      struct item *i = new_item(PIC, h.arg); i->w = p.width; i->h = p.height; i->data = malloc(h.len); if (!i->data) abort();
      port_io(0, i->data, h.len);
      if (s && !s->resets && !s->dead) { put(&s->out, i); advance(s); } else free_item(i);
      return;
   }
   if (h.len) { syslog(LOG_ERR, "bad message from the Mac"); exit(1); }
   if (!s) return;
   switch (h.type) {
   case MVP_DECODED: s->sent--; event_id(s, NOTIFY_END_OF_BITSTREAM_BUFFER, h.arg); break;
   case MVP_FLUSHED: if (!s->resets) put(&s->out, new_item(PIC_FLUSHED, 0)); break;
   case MVP_RESET_DONE: s->resets--; event_id(s, RESET_RESPONSE, SUCCESS); break;
   case MVP_ERROR: event_id(s, NOTIFY_ERROR, PLATFORM_FAILURE); break;
   }
   advance(s);
}
static int open_session(uint32_t codec) {
   int sv[2], size = 1 << 20; if (codec >= MVP_NUM_CODECS || !(caps >> codec & 1) || socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv)) return -1;
   struct session *s = calloc(1, sizeof *s); if (!s) { close(sv[0]); close(sv[1]); return -1; }
   setsockopt(sv[0], SOL_SOCKET, SO_SNDBUF, &size, sizeof size);
   s->id = next_id++; s->sock = sv[0]; s->drm = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC); s->next = sessions; sessions = s; s->busy = now();
   to_host(MVP_OPEN, s, codec, NULL, 0); syslog(LOG_INFO, "session %u: codec %u", s->id, codec); return sv[1];
}
static void close_dead(void) {
   for (struct session **p = &sessions, *s; (s = *p);) {
      if (!s->dead) { p = &s->next; continue; }
      *p = s->next; to_host(MVP_CLOSE, s, 0, NULL, 0); struct item *i;
      while ((i = take(&s->in)) || (i = take(&s->out))) free_item(i);
      for (int k = 0; k < MAX_BUFFERS; k++) drop_buffer(s, &s->buf[k]);
      syslog(LOG_INFO, "session %u: closed after %u pictures in %.1f s", s->id, s->pictures, now() - s->busy);
      close(s->sock); if (s->drm >= 0) close(s->drm); free(s);
   }
}

/* D-Bus */

static DBusHandlerResult on_message(DBusConnection *c, DBusMessage *m, void *data) {
   DBusMessage *r = NULL; int fd = -1;
   if (dbus_message_is_method_call(m, BUS_NAME, "GetCaps")) {
      if ((r = dbus_message_new_method_return(m))) dbus_message_append_args(r, DBUS_TYPE_UINT32, &caps, DBUS_TYPE_INVALID);
   } else if (dbus_message_is_method_call(m, BUS_NAME, "Open")) {
      DBusError e; dbus_error_init(&e); uint32_t codec;
      if (dbus_message_get_args(m, &e, DBUS_TYPE_UINT32, &codec, DBUS_TYPE_INVALID)) fd = open_session(codec);
      dbus_error_free(&e);
      if (fd < 0) r = dbus_message_new_error(m, "org.freedesktop.DBus.Error.Failed", "can't open a decoder");
      else if ((r = dbus_message_new_method_return(m))) dbus_message_append_args(r, DBUS_TYPE_UNIX_FD, &fd, DBUS_TYPE_INVALID); /* dups it */
   } else return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
   if (r) { dbus_connection_send(c, r, NULL); dbus_connection_flush(c); dbus_message_unref(r); }
   if (fd >= 0) close(fd);
   return DBUS_HANDLER_RESULT_HANDLED;
}
static int open_port(void) {
   DIR *d = opendir("/sys/class/virtio-ports"); struct dirent *e; int fd = -1; char p[512], name[64];
   while (d && fd < 0 && (e = readdir(d))) {
      snprintf(p, sizeof p, "/sys/class/virtio-ports/%s/name", e->d_name); FILE *f = fopen(p, "re"); if (!f) continue;
      if (fgets(name, sizeof name, f) && !strncmp(name, MVP_PORT_NAME, strlen(MVP_PORT_NAME))) { snprintf(p, sizeof p, "/dev/%s", e->d_name); fd = open(p, O_RDWR | O_CLOEXEC); }
      fclose(f);
   }
   if (d) closedir(d); return fd;
}

int main(void) {
   openlog("mac-videod", LOG_PID, LOG_DAEMON);
   if ((port = open_port()) < 0) { syslog(LOG_NOTICE, "QEMU has no mac-video-port; no hardware video decoding"); return 0; }
   while (!caps) read_port(); /* the first message */
   DBusError e; dbus_error_init(&e); DBusConnection *c = dbus_connection_open_private(BUS_ADDRESS, &e); int bus;
   if (c) dbus_connection_set_exit_on_disconnect(c, 0);
   DBusObjectPathVTable t = {.message = on_message};
   if (!c || !dbus_bus_register(c, &e) || !dbus_connection_register_object_path(c, BUS_PATH, &t, NULL) ||
       dbus_bus_request_name(c, BUS_NAME, DBUS_NAME_FLAG_DO_NOT_QUEUE, &e) != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER || !dbus_connection_get_unix_fd(c, &bus)) {
      syslog(LOG_ERR, "D-Bus: %s", e.message ? e.message : "name taken"); return 1;
   }
   syslog(LOG_INFO, "ready, codecs %#x", caps);
   for (;;) {
      struct pollfd p[2 + MVP_MAX_SESSIONS] = {{port, POLLIN}, {bus, POLLIN}}; struct session *at[2 + MVP_MAX_SESSIONS]; int n = 2, old = 0;
      for (struct session *s = sessions; s && n < 2 + MVP_MAX_SESSIONS; s = s->next) { p[n] = (struct pollfd){s->sock, POLLIN}; at[n++] = s; old |= s->since && !s->waiting && s->out.first; }
      if (poll(p, n, old ? 100 : -1) < 0) { if (errno == EINTR) continue; return 1; }
      if (old) for (struct session *s = sessions; s; s = s->next) if (s->since) advance(s);
      if (p[1].revents) { dbus_connection_read_write(c, 0); while (dbus_connection_dispatch(c) == 0 /* DATA_REMAINS */); if (!dbus_connection_get_is_connected(c)) return 1; }
      for (int i = 2; i < n; i++) if (p[i].revents) read_socket(at[i]);
      if (p[0].revents & POLLIN) read_port(); else if (p[0].revents) { syslog(LOG_ERR, "the port to the Mac closed"); return 1; }
      close_dead();
   }
}
