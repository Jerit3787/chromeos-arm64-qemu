#!/bin/bash
# The Mac's processor speed reaches ChromeOS. Run it in ChromeOS as root. (exit 0 = pass)
bad=0; check() { if [ "$1" = 1 ]; then echo "ok    $2"; else echo "FAIL  $2"; bad=1; fi; }
C=/sys/devices/system/cpu; n=$(nproc); have=$(ls -d $C/cpu[0-9]*/cpufreq 2>/dev/null | wc -l); f() { cat $C/cpu0/cpufreq/$1 2>/dev/null || echo 0; }
check $((have == n)) "$have of $n processors have a speed"
max=$(f cpuinfo_max_freq); min=$(f cpuinfo_min_freq); check $((max > 2000000 && max < 9000000 && min > 100000 && min < max)) "from $min to $max kHz"
f scaling_cur_freq > /dev/null; sleep 2; idle=$(f scaling_cur_freq); check $((idle >= min && idle <= max)) "with little to do: $idle kHz"
for i in 1 2; do timeout 5 sh -c 'while :; do :; done' & done; sleep 2; f scaling_cur_freq > /dev/null; sleep 2; busy=$(f scaling_cur_freq); wait
check $((busy >= max / 2 && busy <= max)) "with two processors busy: $busy kHz"
h=$(cros-health-tool telem --category=cpu 2>/dev/null); check $([ "$(echo "$h" | grep -c '"scaling_current_frequency_khz": "0"')" = 0 ] && [ "$(echo "$h" | grep -c scaling_current)" = "$n" ] && echo 1 || echo 0) "cros_healthd has a speed for each processor"
check $([ -e /sys/bus/soc/devices/soc0 ] && echo 0 || echo 1) "no made-up chip name, which would reach Android's games"
g=$(cat $C/cpufreq/policy*/scaling_governor 2>/dev/null | sort -u); echo schedutil > $C/cpufreq/policy0/scaling_governor && r=1 || r=0; check $r "ChromeOS can choose its speed plan (it chose: $g)"
new=$(awk -v t="$(date -u -d "$(uptime -s)" +%Y-%m-%dT%H:%M:%S)" '$1 >= t' /var/log/messages | grep -a -c -E " resourced\[.*cpufreq.*(Invalid|failed)"); check $((new == 0)) "$new failures in ChromeOS's resource manager since the start"
sum=$(cat $C/cpu[0-9]*/cpu_capacity | sort -u); check $([ "$sum" = 1024 ] && echo 1 || echo 0) "the scheduler sees full speed: $sum"
exit $bad
