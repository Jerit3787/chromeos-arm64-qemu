# line.sh SECS mode... : 200 MB, random access, thousands/s for each second. no: small pages. yes: small pages, merged in second 7. large: large pages from the start.
# Background merging (khugepaged) is off, and no other VM may run.
S=$1; shift; H=/sys/kernel/mm/transparent_hugepage; echo 3600000 > $H/khugepaged/scan_sleep_millisecs
pgrep -x crosvm >/dev/null && { stop arcvm-pre-login-services; pkill -x crosvm; sleep 2; } 2>/dev/null
sed "s/nbsec=[0-9]*/nbline=$S/; s/timeout [0-9]*/timeout $((S*3+15))/" /tmp/nb > /tmp/nbl
large() { awk '/^[0-9a-f]+-/{g=/crosvm_guest/} g&&/^Rss/{r+=$2} g&&/^ShmemPmd/{h+=$2} END{printf "%d/%d", h/1024, r/1024}' /proc/$1/smaps; }
for m in $*; do [ $m = large ] && echo always > $H/shmem_enabled || echo never > $H/shmem_enabled; rm -f /tmp/nbs /tmp/o; bash /tmp/nbl 4 200 8 2>/dev/null > /tmp/o &
for i in $(seq 100); do grep -qa "NB line" /tmp/nbs 2>/dev/null && break; sleep .2; done; sleep 6; set -- $(pgrep -fx "crosvm run .*ir.cpio.*"); P=$1; echo "crosvm processes: $(pgrep -x crosvm | wc -l), mine: $#"; a=$(large $P); t=; [ $m = yes ] && t=$(/usr/local/nb/vm-hugepages $P); n=$(grep -a "NB line" /tmp/nbs | wc -w); b=$(large $P); wait
echo "$m | large MB $a -> $b | $(grep -a rc /tmp/o | tr -d '\r') | ${t:+merged by second $((n-1)): }$t"; done; echo always > $H/shmem_enabled
