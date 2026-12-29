#!/bin/bash
# pte-test.sh KERNEL INIT.cpio, in ChromeOS, as root: time how Android's kernel maps memory, in a small VM.
# INIT.cpio holds pte-init.c as /init, built with "zig cc -target aarch64-linux-musl -static".
S=$(mktemp -u /tmp/pte.XXXX)
timeout ${TIME:-50} crosvm --no-syslog --log-level error run --disable-sandbox --cpus 2 --mem 300 --socket $S --serial type=stdout,hardware=serial,num=1,console=true \
  --initrd "$2" --params "console=ttyS0 quiet panic=-1 rdinit=/init" "$1" 2>&1 < /dev/null | tr -d '\r' | grep -a -E "^(time|DONE|FAIL)" | sort | uniq
rm -f $S
