# linux-vm.sh small|now|fixed MB: how fast is new memory in a Linux VM that crosvm starts with ChromeOS's options, and does ChromeOS hold it in large pages?
# As root in a ChromeOS copy without Android running, with Linux's tools (termina-tools-dlc) installed. small: only 4 KiB pages; now: with a balloon;
# fixed: like guest/android-memory/baguette_dev.conf (vm-reserve-memory has to run). Put these in /usr/local/lm/root, plus empty proc/ and dev/:
# init = tests/nested-memory/vm-init.c, page-cost = tests/nested-memory/page-cost.c (zig cc -target aarch64-linux-musl -static -O2)
cd /usr/local/lm; M=$1; MB=$2; I=/usr/local/lm/d.img; rm -f $I d.log; truncate -s 100M $I; chmod 755 root/*; mkfs.ext4 -q -d root $I >/dev/null 2>&1
K=/run/imageloader/termina-tools-dlc/package/root/vm_kernel; [ -e $K ] || dlcservice_util --install --id=termina-tools-dlc >/dev/null 2>&1; [ -e $K ] || { echo "no kernel"; exit 1; }
O=/sys/kernel/mm/transparent_hugepage/shmem_enabled; W=$(grep -o '\[.*\]' $O | tr -d '[]'); [ $M = small ] && echo never > $O
B="--balloon-bias-mib 48"; [ $M = fixed ] && B=--no-balloon; T=$(date -u +%FT%T)
setsid /usr/bin/crosvm --syslog-tag "VM(77)" run --cpus 4 $B --mem $MB --disable-sandbox --block path=$I,ro=true --serial type=file,path=/usr/local/lm/d.log,hardware=serial,num=1,console=true,earlycon=true -p "root=/dev/vda ro init=/init" $K > d.out 2>&1 < /dev/null & 
for i in $(seq 60); do sleep .4; grep -a -q "PAGES done" d.log 2>/dev/null && break; done; P=$(pgrep -f 'crosvm --syslog-tag VM.77' | head -1); X=$(root/page-cost map $P)
echo "$M $MB MB; 2 MiB blocks: large $(echo "$X" | tr -cd H | wc -c), small $(echo "$X" | tr -cd s | wc -c)"; grep -a -o "PAGES.*" d.log | tr -d '\r'; [ -s d.log ] || tail -3 d.out; grep -h -a "vm-reserve-memory" /var/log/messages | awk -v t="$T" '$1 >= t' | sed 's/.*reserve-memory/helper/'
pkill -f 'crosvm --syslog-tag VM.77'; sleep .7; echo $W > $O; rm -f $I
