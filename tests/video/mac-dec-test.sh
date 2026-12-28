#!/bin/bash
# mac-dec-test.sh <qemu source> <work dir>: the Mac decoder must give the same pictures, in the same
# order, as ffmpeg's software decoder.
set -e; Q=$1; W=$2; H="$(cd "$(dirname "$0")" && pwd)"; mkdir -p "$W"; cd "$W"
cc -g -O1 -Wall -fsanitize=address,undefined -I"$Q/hw/char" "$H/mac-dec-test.c" "$Q/hw/char/mac-video-dec.c" $(pkg-config --cflags --libs glib-2.0 libavformat libavcodec libavutil) -framework VideoToolbox -framework CoreMedia -framework CoreVideo -framework CoreFoundation -Wno-deprecated-declarations -o dectest
src() { echo "-f lavfi -i testsrc2=size=$1:rate=30:duration=${2:-2},format=yuv420p"; }
mk() { [ -s "$1" ] || ffmpeg -y -loglevel error "${@:2}" "$1" & }
mk a.h264 $(src 640x360) -c:v libx264 -preset fast -bf 3 -g 30
mk b.h264 $(src 1920x1080 1) -c:v libx264 -preset fast -bf 4 -refs 4 -x264-params b-pyramid=normal
mk c.h264 $(src 854x480) -c:v libx264 -profile:v baseline -preset fast
mk d.h264 $(src 1280x720) -c:v h264_videotoolbox -bf 2 -b:v 3M
mk e.hevc $(src 640x360) -c:v libx265 -preset fast -x265-params "log-level=0:open-gop=1:keyint=20:bframes=4"
mk f.hevc $(src 1920x1080 1) -c:v libx265 -preset ultrafast -x265-params "log-level=0:bframes=3"
mk g.ivf $(src 640x360 3) -c:v libvpx-vp9 -deadline realtime -cpu-used 5 -b:v 1M -auto-alt-ref 1 -lag-in-frames 25
mk h.ivf $(src 854x480) -c:v libvpx-vp9 -deadline realtime -cpu-used 8 -b:v 1M -lag-in-frames 0
mk i.ivf $(src 853x479 1) -c:v libvpx-vp9 -deadline realtime -cpu-used 8 -b:v 1M
mk j.h264 $(src 640x360 1) -c:v libx264 -preset fast -pix_fmt yuvj420p -color_range pc
wait
want() { for f in "$@"; do ffmpeg -loglevel error -i "$f" -fps_mode passthrough -pix_fmt nv12 -f framemd5 - | awk -F'[,#]' -v s="$(ffprobe -v error -select_streams v -show_entries stream=width,height -of csv=p=0:s=x "$f" | head -1)" '/^[0-9]/{gsub(/ /,"",$6); print s, $6}'; done; }
fail=0
check() { name=$1; shift; ./dectest "$@" > got.$name 2> err.$name || true; want "$@" > want.$name
  if cmp -s got.$name want.$name && [ -s want.$name ]; then echo "ok   $name ($(wc -l < got.$name | tr -d ' ') pictures)"; else echo "FAIL $name: $(wc -l < got.$name) of $(wc -l < want.$name) pictures, $(diff got.$name want.$name | grep -c '^<') wrong; $(tail -1 err.$name)"; fail=1; fi; }
for f in a.h264 b.h264 c.h264 d.h264 e.hevc f.hevc g.ivf h.ivf i.ivf j.h264; do check $f $f; done
check size-change-h264 a.h264 c.h264 b.h264; check size-change-vp9 g.ivf h.ivf g.ivf; check size-change-hevc e.hevc f.hevc
# Starting in the middle, after a seek: the pictures from the next key frame on must be right.
for t in "a.h264 27" "e.hevc 21" "e.hevc 25"; do set -- $t; ./dectest -skip $2 $1 > got.seek 2> err.seek; want $1 > want.seek
  n=$(wc -l < got.seek | tr -d ' '); if [ "$n" -gt 5 ] && [ "$(tail -n $n want.seek | cksum)" = "$(cksum < got.seek)" ]; then echo "ok   seek $1+$2 ($n pictures)"; else echo "FAIL seek $1+$2: $n pictures"; fail=1; fi; done
for f in a.h264 e.hevc g.ivf; do for s in 1 2 3 4 5 6; do ./dectest -damage $s $f > /dev/null 2> err.dmg || { echo "FAIL damaged $f seed $s"; grep -m3 -E "ERROR|runtime|#[0-3] " err.dmg; fail=1; }; grep -q "runtime error" err.dmg && { echo "FAIL damaged $f seed $s: $(grep -m1 'runtime error' err.dmg)"; fail=1; }; done; echo "done damaged $f x6"; done
exit $fail
