#!/bin/bash
# arc-enc-test.sh INIT.cpio IN.nv12 OUT.h264 WxH PICTURES [BITRATE [KEY_AT [RAISE_AT]]], in ChromeOS, as root: encode in a small VM with Android's
# kernel and crosvm's sandboxed video device. INIT.cpio holds arc-enc-init.c as /init, built with "zig cc -target aarch64-linux-musl -static".
# The shared folder is needed, as in Android: for its quotas crosvm starts libdbus before it forks the video device, whose sandbox forbids a
# call (getresuid) that this makes.
T=$(mktemp -d /tmp/arcenc.XXXX); truncate -s 64M $T/out; mkdir $T/share
RUN='exec crosvm --no-syslog --log-level info run --wayland-sock /run/chrome/wayland-0 --cpus 2 --mem 700 --socket '$T'/sock --gpu context-types=cross-domain,fixed-blob-mapping=true --shared-dir '$T'/share:_data:type=fs:privileged_quota_uids=0 --video-encoder libvda --block '$2',ro=true --block '$T'/out --serial type=stdout,hardware=serial,num=1,console=true --initrd '$1' --params "console=ttyS0 quiet panic=-1 rdinit=/init enc='$4,$5,${6:-4000000},${7:--1},${8:--1}'" /opt/google/vms/android/vmlinux'
env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin timeout ${TIME:-60} bash -c "$RUN" > $T/log 2>&1; r=$?
n=$(od -An -tu4 -N4 $T/out | tr -d ' '); tail -c +513 $T/out | head -c "${n:-0}" > "$3"; grep -a -E "DONE|FAIL|buffer:|control|frame rate|/dev/video" $T/log; grep -a -q DONE $T/log || { echo "status $r"; tail -${LINES_:-25} $T/log; }
rm $T/out $T/log; rm -f $T/sock; rmdir $T/share $T
