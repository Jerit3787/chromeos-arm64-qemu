/* Decode files with the Mac decoder core that QEMU's video port uses and print each picture's MD5, to
 * compare with ffmpeg's software decoder (see mac-dec-test.sh).
 * Usage: mac-dec-test [-skip N] [-damage SEED] file... : all files go through one decoder, as a stream
 * whose resolution changes would. */
#include "mac-video-dec.h"
#include <CommonCrypto/CommonDigest.h>
#include <CoreVideo/CoreVideo.h>
#include <libavformat/avformat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int shown;
static void out(void *o, int32_t id, CVPixelBufferRef pic) {
   CC_MD5_CTX c; unsigned char md[16]; size_t w = CVPixelBufferGetWidth(pic), h = CVPixelBufferGetHeight(pic);
   CVPixelBufferLockBaseAddress(pic, 1); CC_MD5_Init(&c);
   for (int i = 0; i < 2; i++) { const uint8_t *p = CVPixelBufferGetBaseAddressOfPlane(pic, i); size_t s = CVPixelBufferGetBytesPerRowOfPlane(pic, i);
      for (size_t y = 0; y < (i ? (h + 1) / 2 : h); y++) CC_MD5_Update(&c, p + y * s, i ? (w + 1) / 2 * 2 : w); }
   CVPixelBufferUnlockBaseAddress(pic, 1); CC_MD5_Final(md, &c);
   printf("%zux%zu ", w, h); for (int i = 0; i < 16; i++) printf("%02x", md[i]); printf("\n"); shown++;
}

int main(int argc, char **argv) {
   MacVideoDec *d = NULL; int skip = 0, n = 0; unsigned seed = 0;
   for (int a = 1; a < argc; a++) {
      if (!strcmp(argv[a], "-skip")) { skip = atoi(argv[++a]); continue; }
      if (!strcmp(argv[a], "-damage")) { seed = atoi(argv[++a]); srand(seed); continue; }
      AVFormatContext *f = NULL; if (avformat_open_input(&f, argv[a], NULL, NULL) || avformat_find_stream_info(f, NULL) < 0) return 2;
      enum AVCodecID id = f->streams[0]->codecpar->codec_id;
      if (!d) d = mvd_new(id == AV_CODEC_ID_VP9 ? MVD_VP9 : id == AV_CODEC_ID_HEVC ? MVD_HEVC : MVD_H264, out, NULL);
      if (!d) { fprintf(stderr, "no decoder\n"); return 2; }
      AVPacket *p = av_packet_alloc(); int k = 0;
      while (av_read_frame(f, p) >= 0) {
         if (k++ >= skip || k == 1) { /* the first has the parameter sets */
            if (seed && p->size > 8) for (int i = 0; i < 6; i++) p->data[rand() % p->size] = rand();
            if (!mvd_decode(d, n++, p->data, seed ? rand() % (p->size + 1) : p->size)) { fprintf(stderr, "gave up at %d\n", n); break; }
            if (skip && k == 1) mvd_reset(d);
         }
         av_packet_unref(p);
      }
      av_packet_free(&p); avformat_close_input(&f);
   }
   mvd_flush(d); mvd_free(d); fprintf(stderr, "%d in, %d out\n", n, shown); return 0;
}
