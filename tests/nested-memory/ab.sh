# ab.sh mb "mode:cpus ..." ; also shows how much of the VM's memory was in large blocks and the faults KVM handled
mb=$1; shift; H=/sys/kernel/mm/transparent_hugepage/shmem_enabled; old=$(sed 's/.*\[\(.*\)\].*/\1/' $H)
for x in $*; do m=${x%%:*}; c=${x##*:}; echo $m > $H; e=$(cat /sys/kernel/debug/kvm/exits); (sleep 5; for p in $(pgrep -x crosvm); do awk '/^[0-9a-f]+-/{g=/crosvm_guest/} g&&/^Rss/{r+=$2} g&&/^ShmemPmd/{h+=$2} END{if(r>40000) printf "%d of %d MB large", h/1024, r/1024}' /proc/$p/smaps; done > /tmp/hp) & r=$(timeout 40 bash /tmp/nb $c $mb 8 2>/dev/null | grep -a rc); wait; echo "$m $c | $(cat /tmp/hp) | exits $(( $(cat /sys/kernel/debug/kvm/exits)-e )) | $r"; done
echo $old > $H
