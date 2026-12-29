/* Encode raw pictures with the Mac encoder core that QEMU's video port uses (see mac-enc-test.sh).
 * Usage: mac-enc-test WxH IN.nv12 OUT.h264 [option...]; prints "number key size" for each encoded picture.
 *   -profile 0|1|2: baseline, main, high; -rate BITS, -peak BITS, -cbr, -fps N
 *   -key N: ask for a key frame at picture N; -change N BITS FPS: other settings from picture N on
 *   -flush N: flush before picture N, when all earlier ones must have come out
 *   -invalidate N: the Mac takes the encoder away before picture N, as after sleep
 *   -open: only try to open the encoder */
#include "mac-video-enc.c"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

static FILE *f; static int shown; static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static void out(void *o, int32_t id, bool key, const uint8_t *data, size_t len) {
   pthread_mutex_lock(&m); printf("%d %d %zu\n", id, key, len); shown++; fwrite(data, 1, len, f); pthread_mutex_unlock(&m);
}
int main(int argc, char **argv) {
   MveConfig c = {.profile = MVE_BASELINE, .bitrate = 2000000, .framerate = 30}; int key = -1, change = -1, flush = -1, inval = -1, open = 0; uint32_t rate = 0, fps = 0;
   if (argc < 4 || sscanf(argv[1], "%ux%u", &c.width, &c.height) != 2) return 2;
   for (int i = 4; i < argc; i++) {
#define O(s) !strcmp(argv[i], s)
      if (O("-profile")) c.profile = atoi(argv[++i]); else if (O("-rate")) c.bitrate = strtoul(argv[++i], 0, 0); else if (O("-peak")) c.peak = strtoul(argv[++i], 0, 0);
      else if (O("-cbr")) c.cbr = true; else if (O("-fps")) c.framerate = strtoul(argv[++i], 0, 0); else if (O("-key")) key = atoi(argv[++i]); else if (O("-flush")) flush = atoi(argv[++i]);
      else if (O("-invalidate")) inval = atoi(argv[++i]); else if (O("-open")) open = 1; else if (O("-change")) { change = atoi(argv[++i]); rate = strtoul(argv[++i], 0, 0); fps = atoi(argv[++i]); } else return 2;
   }
   if (!mve_supported()) { fprintf(stderr, "no encoder\n"); return 3; }
   MacVideoEnc *e = mve_new(&c, out, NULL); if (!e) { fprintf(stderr, "can't open\n"); return 4; }
   if (open) { mve_free(e); return 0; }
   f = fopen(argv[3], "wb"); FILE *in = fopen(argv[2], "rb"); size_t n = c.width * c.height * 3 / 2; uint8_t *b = malloc(n); int k = 0;
   for (; fread(b, 1, n, in) == n; k++) {
      if (k == change) mve_set_rate(e, rate, 0, c.cbr, fps);
      if (k == flush) { if (!mve_flush(e)) return 5; pthread_mutex_lock(&m); int s = shown; pthread_mutex_unlock(&m); if (s != k) { fprintf(stderr, "%d of %d after the flush\n", s, k); return 5; } }
      if (k == inval) VTCompressionSessionInvalidate(e->vt);
      if (!mve_encode(e, k, b, n, k == key)) { fprintf(stderr, "encode failed at %d\n", k); return 6; }
   }
   if (mve_encode(e, k, b, n - 1, false)) { fprintf(stderr, "took a picture that is too short\n"); return 7; }
   if (!mve_flush(e)) return 5;
   mve_free(e); fclose(f); fprintf(stderr, "%d in, %d out\n", k, shown); return shown != k;
}
