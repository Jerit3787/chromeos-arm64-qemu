#!/bin/bash
# all-large.sh: is the memory of Android's running VM in large pages? As root in ChromeOS, some minutes after Android's first start.
# Exit 0: at most 10 MB in 4 KiB pages. More than that makes Android many times slower under nested HVF.
P=$(pgrep -f '^/usr/bin/crosvm.*ARCVM' | head -1); [ -n "$P" ] || { echo "Android isn't running"; exit 2; }
grep -a "vm-reserve-memory.*pid $P:" /var/log/messages | tail -1 | sed 's/.*pid/pid/'
awk '/^[0-9a-f]+-/ {n = $6} /^Rss:/ {r = $2} /^ShmemPmdMapped:/ {if (n ~ /crosvm_guest/) {all += r; large += $2}}
END {small = (all - large) / 1024; printf "in use: %d MB, in small pages: %d MB\n", all / 1024, small; exit small > 10}' "/proc/$P/smaps"
