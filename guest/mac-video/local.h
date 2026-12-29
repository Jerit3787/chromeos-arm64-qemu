/* Between libvda.so (in crosvm's sandbox) and mac-videod. */
#pragma once
#include <stdint.h>
#include "libvda_decode.h"
#include "libvda_encode.h"
#include "mac-video-proto.h"

#define BUS_NAME "org.qemu.MacVideo"
#define BUS_PATH "/org/qemu/MacVideo"
/* GetCaps() -> u: bit mask of MVP_* codecs; Open(u codec) -> h: a session's socket
 * GetEncoderCaps() and OpenEncoder(u codec): the same for encoding; the session starts with REQ_CONFIG */
#define BUS_ADDRESS "unix:path=/run/dbus/system_bus_socket"

/* A session's socket (SOCK_SEQPACKET) carries these to mac-videod, some with a file descriptor, and
 * vda_event_t the other way: crosvm reads it as the "event pipe". */
enum { REQ_DECODE = 1, REQ_SET_COUNT, REQ_USE_BUFFER, REQ_REUSE_BUFFER, REQ_FLUSH, REQ_RESET };
struct request {
   uint32_t op;
   int32_t id;
   uint32_t offset, size; /* REQ_DECODE; size is also the count for REQ_SET_COUNT */
   uint32_t num_planes;
   video_frame_plane_t planes[2];
};

/* An encoding session's socket carries these, and vea_event_t the other way. */
enum { REQ_CONFIG = 32, REQ_ENCODE, REQ_ENCODE_KEY, REQ_USE_OUTPUT, REQ_SET_RATE, REQ_ENC_FLUSH };
struct enc_request {
   uint32_t op;
   int32_t id;
   uint32_t offset, size; /* REQ_USE_OUTPUT */
   uint32_t num_planes;   /* REQ_ENCODE */
   video_frame_plane_t planes[2];
   int64_t timestamp;
   struct mvp_encoder config; /* REQ_CONFIG; REQ_SET_RATE: only the rate */
};
