# col.sh no|yes|loop : 200 MB with small pages; after 6 s nothing, one merge, or break up and merge over and over
sed "s/nbsec=[0-9]*/nbsec=4/; s/timeout [0-9]*/timeout 45/" /tmp/nb > /tmp/nb5; H=/sys/kernel/mm/transparent_hugepage/shmem_enabled; echo never > $H
bash /tmp/nb5 4 200 8 2>/dev/null > /tmp/o & sleep 6; echo always > $H; P=$(for p in $(pgrep -x crosvm); do echo $(awk '{print $2}' /proc/$p/statm) $p; done | sort -n | tail -1 | cut -d" " -f2)
[ $1 = yes ] && /usr/local/nb/vm-hugepages $P
if [ $1 = loop ]; then n=0; while [ -d /proc/$P ] && [ $n -lt 40 ]; do /usr/local/nb/vm-hugepages $P >> /tmp/l 2>&1; echo 1 > /sys/kernel/debug/split_huge_pages; n=$((n+1)); sleep .2; done; echo "$n rounds; $(tail -2 /tmp/l | head -1)"; fi
wait; echo "$1 | $(grep -a rc /tmp/o)"
