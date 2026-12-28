/* A libvda.so for ChromeOS in a VM on a Mac: crosvm's video decoder calls this in its sandbox, and it
 * only passes the calls on to mac-videod. The original asks Chrome, which has no decoder to offer. */
#include "dbus_min.h"
#include "libvda_encode.h"
#include "local.h"
#include "mac-video-proto.h"
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define EXPORT __attribute__((visibility("default")))

struct impl { vda_capabilities_t caps; vda_input_format_t in[8]; vda_pixel_format_t out[1]; };
struct session { vda_session_info_t info; int fd; };

static DBusMessage *call(const char *method, uint32_t *arg, DBusConnection **conn) {
   DBusError e; dbus_error_init(&e);
   DBusConnection *c = dbus_connection_open_private(BUS_ADDRESS, &e);
   DBusMessage *m, *r = NULL;
   if (c) {
      dbus_connection_set_exit_on_disconnect(c, 0);
      if (dbus_bus_register(c, &e) && (m = dbus_message_new_method_call(BUS_NAME, BUS_PATH, BUS_NAME, method))) {
         if (!arg || dbus_message_append_args(m, DBUS_TYPE_UINT32, arg, DBUS_TYPE_INVALID)) r = dbus_connection_send_with_reply_and_block(c, m, 5000, &e);
         dbus_message_unref(m);
      }
   }
   dbus_error_free(&e); *conn = c; return r;
}
static void done(DBusConnection *c, DBusMessage *r) { if (r) dbus_message_unref(r); if (c) { dbus_connection_close(c); dbus_connection_unref(c); } }

EXPORT void *initialize(vda_impl_type_t type) {
   DBusConnection *c; DBusError e; dbus_error_init(&e); uint32_t mask = 0;
   DBusMessage *r = call("GetCaps", NULL, &c);
   if (r) dbus_message_get_args(r, &e, DBUS_TYPE_UINT32, &mask, DBUS_TYPE_INVALID);
   done(c, r); dbus_error_free(&e);
   if (!mask) return NULL;
   struct impl *i = calloc(1, sizeof *i); if (!i) return NULL;
   static const struct { int codec; vda_profile_t profile; } p[] = {{MVP_H264, H264PROFILE_BASELINE}, {MVP_H264, H264PROFILE_MAIN},
      {MVP_H264, H264PROFILE_HIGH}, {MVP_VP9, VP9PROFILE_PROFILE0}, {MVP_HEVC, HEVCPROFILE_MAIN}};
   for (size_t k = 0; k < sizeof p / sizeof *p; k++)
      if (mask >> p[k].codec & 1) i->in[i->caps.num_input_formats++] = (vda_input_format_t){p[k].profile, 16, 16, 4096, 4096};
   i->out[0] = NV12; i->caps.input_formats = i->in; i->caps.output_formats = i->out; i->caps.num_output_formats = 1;
   return i;
}
EXPORT void deinitialize(void *impl) { free(impl); }
EXPORT const vda_capabilities_t *get_vda_capabilities(void *impl) { return &((struct impl *)impl)->caps; }

EXPORT vda_session_info_t *init_decode_session(void *impl, vda_profile_t p) {
   uint32_t codec = p >= H264PROFILE_MIN && p <= H264PROFILE_MAX ? MVP_H264 : p == VP9PROFILE_PROFILE0 ? MVP_VP9 : p == HEVCPROFILE_MAIN ? MVP_HEVC : MVP_NUM_CODECS;
   if (codec == MVP_NUM_CODECS) return NULL;
   DBusConnection *c; DBusError e; dbus_error_init(&e); int fd = -1;
   DBusMessage *r = call("Open", &codec, &c);
   if (r) dbus_message_get_args(r, &e, DBUS_TYPE_UNIX_FD, &fd, DBUS_TYPE_INVALID);
   done(c, r); dbus_error_free(&e);
   if (fd < 0) return NULL;
   struct session *s = calloc(1, sizeof *s); if (!s) { close(fd); return NULL; }
   s->fd = fd; s->info.ctx = s; s->info.event_pipe_fd = fd; return &s->info;
}
/* crosvm may still hold a copy of the socket, so closing it isn't enough. A message that isn't a whole request ends the session in
 * mac-videod. Not shutdown(): crosvm's sandbox kills the process for it, and Android with it. */
EXPORT void close_decode_session(void *impl, vda_session_info_t *i) { struct session *s = i->ctx; send(s->fd, "", 1, MSG_NOSIGNAL | MSG_DONTWAIT); close(s->fd); free(s); }

/* Takes ownership of @fd. */
static vda_result_t request(void *ctx, const struct request *q, int fd) {
   struct iovec v = {(void *)q, sizeof *q}; union { struct cmsghdr h; char b[CMSG_SPACE(sizeof(int))]; } u = {0};
   struct msghdr m = {.msg_iov = &v, .msg_iovlen = 1};
   if (fd >= 0) {
      m.msg_control = &u; m.msg_controllen = sizeof u; u.h.cmsg_level = SOL_SOCKET; u.h.cmsg_type = SCM_RIGHTS; u.h.cmsg_len = CMSG_LEN(sizeof(int));
      memcpy(CMSG_DATA(&u.h), &fd, sizeof fd);
   }
   ssize_t n = sendmsg(((struct session *)ctx)->fd, &m, MSG_NOSIGNAL);
   if (fd >= 0) close(fd);
   return n == sizeof *q ? SUCCESS : PLATFORM_FAILURE;
}
EXPORT vda_result_t vda_decode(void *c, int32_t id, int fd, uint32_t offset, uint32_t n) { return request(c, &(struct request){REQ_DECODE, id, offset, n}, fd); }
EXPORT vda_result_t vda_set_output_buffer_count(void *c, size_t n) { return request(c, &(struct request){.op = REQ_SET_COUNT, .size = n}, -1); }
EXPORT vda_result_t vda_use_output_buffer(void *c, int32_t id, vda_pixel_format_t f, int fd, size_t n, video_frame_plane_t *p, uint64_t modifier) {
   struct request q = {REQ_USE_BUFFER, id, .num_planes = n};
   if (f != NV12 || n < 1 || n > 2) { close(fd); return INVALID_ARGUMENT; }
   memcpy(q.planes, p, n * sizeof *p); return request(c, &q, fd);
}
EXPORT vda_result_t vda_reuse_output_buffer(void *c, int32_t id) { return request(c, &(struct request){REQ_REUSE_BUFFER, id}, -1); }
EXPORT vda_result_t vda_flush(void *c) { return request(c, &(struct request){REQ_FLUSH}, -1); }
EXPORT vda_result_t vda_reset(void *c) { return request(c, &(struct request){REQ_RESET}, -1); }

/* There is no encoder; without Chrome's, the original's initialize_encode() fails as well. */
EXPORT void *initialize_encode(vea_impl_type_t t) { return NULL; }
EXPORT void deinitialize_encode(void *i) {}
EXPORT const vea_capabilities_t *get_vea_capabilities(void *i) { return NULL; }
EXPORT vea_session_info_t *init_encode_session(void *i, vea_config_t *c) { return NULL; }
EXPORT void close_encode_session(void *i, vea_session_info_t *s) {}
EXPORT int vea_encode(void *c, vea_input_buffer_id_t b, int fd, size_t n, video_frame_plane_t *p, int64_t t, uint8_t k) { close(fd); return -1; }
EXPORT int vea_use_output_buffer(void *c, vea_output_buffer_id_t b, int fd, uint32_t o, uint32_t n) { close(fd); return -1; }
EXPORT int vea_flush(void *c) { return -1; }
EXPORT int vea_request_encoding_params_change(void *c, vea_bitrate_t b, uint32_t r) { return -1; }
