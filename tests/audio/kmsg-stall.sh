#!/bin/bash
# On ChromeOS, as root: how long do Android's kernel messages hold up its processors?   kmsg-stall.sh INITRD [RUNS]
# "now" = crosvm's own serial console (goes to /dev/null), "fixed" = the options from guest/android-memory/arcvm_dev.conf
K=/opt/google/vms/android/vmlinux; I=$1; O=$(mktemp -d /tmp/ks.XXXX)
run() { local n=$1; shift; rm -f $O/out; : > $O/out
  timeout 28 crosvm run --disable-sandbox --cpus 4 --mem 512 --initrd "$I" --params "rdinit=/init printk.devkmsg=on" --serial "type=file,hardware=serial,num=2,path=$O/out" "$@" "$K" </dev/null >/dev/null 2>$O/err
  echo "$n: $(cat $O/out | tr -d '\r')"; [ -s $O/out ] || tail -4 $O/err; }
for r in $(seq ${2:-1}); do
  run now
  run fixed --serial type=sink,hardware=serial,num=1 --params console=ttynull
done; rm -rf $O
