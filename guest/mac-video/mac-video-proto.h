/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * What goes over the "org.qemu.mac-video" virtio-serial port. Everything is little-endian. A message
 * is a header followed by @len bytes. The guest picks the session numbers. A session decodes or encodes.
 */
#ifndef MAC_VIDEO_PROTO_H
#define MAC_VIDEO_PROTO_H

#include <stdint.h>

#define MVP_PORT_NAME "org.qemu.mac-video"
#define MVP_MAX_DATA (16u << 20)
#define MVP_MAX_SESSIONS 32

enum {
    /* guest to host */
    MVP_OPEN = 1, /* arg: codec */
    MVP_DECODE,   /* arg: id, data: an access unit */
    MVP_FLUSH,    /* output everything, then answer MVP_FLUSHED */
    MVP_RESET,    /* drop everything, then answer MVP_RESET_DONE */
    MVP_CLOSE,
    MVP_OPEN_ENCODER, /* arg: codec, data: struct mvp_encoder */
    MVP_ENCODE,       /* arg: id, data: NV12 without padding */
    MVP_ENCODE_KEY,   /* the same, to be made a key frame */
    MVP_SET_RATE,     /* data: struct mvp_rate; from the next picture on */
    /* host to guest */
    MVP_CAPS = 16,  /* arg: bit mask of codecs, session: 0; sent when the port is opened */
    MVP_PICTURE,    /* arg: id, data: struct mvp_picture, then NV12 without padding */
    MVP_DECODED,    /* arg: id; that access unit, or picture to encode, has been dealt with */
    MVP_FLUSHED,
    MVP_RESET_DONE,
    MVP_ERROR,      /* the session is unusable */
    MVP_ENCODER_CAPS, /* like MVP_CAPS, and sent before it */
    MVP_ENCODED,      /* arg: id, data: the encoded picture; one for each, in the same order */
    MVP_ENCODED_KEY,  /* the same, for a key frame */
};

enum { MVP_H264, MVP_VP9, MVP_HEVC, MVP_NUM_CODECS };

struct mvp_header {
    uint32_t type, session;
    int32_t arg;
    uint32_t len;
};

struct mvp_picture {
    uint32_t width, height;
};

struct mvp_rate {
    uint32_t bitrate, peak; /* bits per second; peak: 0 if there is no limit */
    uint32_t cbr, framerate;
};

struct mvp_encoder {
    uint32_t width, height;
    uint32_t profile; /* H.264: 0 baseline, 1 main, 2 high */
    struct mvp_rate rate;
};

#endif
