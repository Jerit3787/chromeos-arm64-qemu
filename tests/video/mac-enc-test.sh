#!/bin/bash
# mac-enc-test.sh <qemu source> <work dir>: encode with the Mac encoder core, decode with ffmpeg's software decoder and compare.
set -e; Q=$1; W=$2; H="$(cd "$(dirname "$0")" && pwd)"; mkdir -p "$W"; cd "$W"
cc -g -O1 -Wall -fsanitize=address,undefined -I"$Q/hw/char" "$H/mac-enc-test.c" $(pkg-config --cflags --libs glib-2.0) -framework VideoToolbox -framework CoreMedia -framework CoreVideo -framework CoreFoundation -o enctest
raw() { [ -s "$1" ] || ffmpeg -y -loglevel error -f lavfi -i "$2" -pix_fmt nv12 -f rawvideo "$1" & }
raw a.nv12 testsrc2=size=640x360:rate=30:duration=3
raw b.nv12 testsrc2=size=1920x1080:rate=30:duration=1
raw c.nv12 testsrc2=size=176x144:rate=30:duration=1
raw d.nv12 testsrc2=size=854x482:rate=30:duration=1
raw e.nv12 testsrc2=size=1080x1920:rate=30:duration=1
raw n.nv12 "nullsrc=size=640x360:rate=30:duration=3,geq=random(1)*255:128:128"
raw g.nv12 testsrc2=size=3840x2160:rate=30:duration=0.3
wait
fail=0; bad() { echo "FAIL $name: $1"; fail=1; }
# enc NAME WxH FILE MINPSNR option...
enc() { name=$1; size=$2; in=$3; min=$4; shift 4; n=$(($(stat -f %z $in) / (${size%x*} * ${size#*x} * 3 / 2)))
  if ! ./enctest $size $in $name.h264 "$@" > out.$name 2> err.$name; then bad "$(tail -1 err.$name)"; return 1; fi
  grep -q "runtime error" err.$name && bad "$(grep -m1 'runtime error' err.$name)"
  [ "$(cut -d' ' -f1 out.$name)" = "$(seq 0 $((n - 1)))" ] || { bad "the pictures aren't 0 to $((n - 1)) in order"; return 1; }
  [ "$(sed -n 1p out.$name | cut -d' ' -f2)" = 1 ] || bad "doesn't start with a key frame"
  # Sizes, number and order of pictures, key frames and their parameter sets as others see them
  ffprobe -v error -show_entries stream=width,height,profile,has_b_frames,level -show_entries frame=key_frame -of compact=p=0 $name.h264 > probe.$name
  grep -q "width=${size%x*}|height=${size#*x}" probe.$name || bad "wrong size: $(tail -1 probe.$name)"
  grep -q "has_b_frames=0" probe.$name || bad "pictures would be held back for reordering"
  [ "$(grep -o '^key_frame=.' probe.$name | cut -d= -f2)" = "$(cut -d' ' -f2 out.$name)" ] || bad "key frames aren't where they're said to be"
  [ "$(ffmpeg -loglevel error -i $name.h264 -c copy -bsf:v trace_headers -f null - 2>&1; ffmpeg -i $name.h264 -c copy -bsf:v trace_headers -f null - 2>&1 | grep -c 'Sequence Parameter Set')" -ge "$(awk '$2' out.$name | wc -l)" ] || bad "a key frame has no parameter sets"
  psnr=$(ffmpeg -nostats -r 30 -i $name.h264 -f rawvideo -pix_fmt nv12 -s $size -r 30 -i $in -lavfi "[0:v]format=yuv420p[x];[1:v]format=yuv420p[y];[x][y]psnr" -f null - 2>&1 | sed -n 's/.*average:\([0-9.inf]*\).*/\1/p')
  awk "BEGIN{exit !(\"$psnr\" == \"inf\" || \"$psnr\" + 0 >= $min)}" || bad "PSNR ${psnr:-?} dB, less than $min"
  rate=$(awk -v n=$n '{s += $3} END{printf "%d", s * 8 * 30 / n / 1000}' out.$name)
  echo "done $name: $n pictures, $(awk '$2' out.$name | wc -l | tr -d ' ') key, PSNR $psnr dB, $rate kbit/s, $(grep -o 'profile=[^|]*' probe.$name)"; }
between() { [ "$1" -ge "$2" ] && [ "$1" -le "$3" ] || bad "$4: $1, not $2 to $3"; }
prof() { grep -q "profile=.*$1|" probe.$name || bad "wrong profile"; }
enc base 640x360 a.nv12 30 -profile 0 && prof Baseline
enc main 640x360 a.nv12 30 -profile 1 && prof Main
enc high 640x360 a.nv12 30 -profile 2 && prof High
enc hd 1920x1080 b.nv12 30 -rate 8000000
enc small 176x144 c.nv12 28 -rate 300000
enc odd 854x482 d.nv12 28
enc portrait 1080x1920 e.nv12 30 -rate 8000000
enc uhd 3840x2160 g.nv12 30 -rate 30000000
enc key 640x360 a.nv12 30 -key 40 && { [ "$(awk '$2{print $1}' out.key | xargs)" = "0 40" ] || bad "key frames at $(awk '$2{print $1}' out.key | xargs)"; }
enc flush 640x360 a.nv12 30 -flush 31
enc again 640x360 a.nv12 30 -invalidate 31
# Hard to encode: the rate has to be kept, and no picture may be dropped (Android would wait for it for ever).
enc cbr 640x360 n.nv12 5 -cbr -rate 3000000 && between $rate 2100 3900 "kbit/s"
enc vbr 640x360 n.nv12 5 -rate 3000000 -peak 4500000 && between $rate 2100 4600 "kbit/s"
enc starved 640x360 n.nv12 3 -cbr -rate 100000
enc change 640x360 n.nv12 5 -cbr -rate 6000000 -change 45 1500000 30 && { x=$(awk '$1 < 45{s += $3} END{print int(s / 45)}' out.change); y=$(awk '$1 >= 60{s += $3} END{print int(s / 30)}' out.change); between $((x * 10 / y)) 25 70 "ten times the size before the change over that after"; }
enc defaults 640x360 a.nv12 5 -rate 6000 -peak 12000 # what crosvm opens before Android has set anything
enc raised 640x360 a.nv12 38 -rate 6000 -peak 12000 -change 1 2000000 30 # and then it only raises the target; the old limit mustn't stay
name=refuse; for s in 641x360 0x0 640x9000 3x3; do ./enctest $s a.nv12 x -open 2> /dev/null && bad "took $s"; done; echo "done refuse"
[ $fail = 0 ] && echo "all ok"; exit $fail
