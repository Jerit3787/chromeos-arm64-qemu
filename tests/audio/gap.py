#!/usr/bin/env python3
"""What did Android's processors do before a sound gap?  usage: gap.py trace[.gz] [milliseconds]
Reads a ChromeOS kernel trace (sched_switch for crosvm_vcpu*, kvm_guest_fault, kvm_wfx, kvm_userspace_exit), prints a line per 20 ms."""
import collections, gzip, re, sys
f = sys.argv[1]; span = float(sys.argv[2]) / 1e3 if len(sys.argv) > 2 else 0.6; step = 0.02
ev = []
for l in (gzip.open if f.endswith('.gz') else open)(f, 'rt', errors='replace'):
    m = re.match(r'\s*(.+)-(\d+)\s+\[(\d+)\]\s+\S+\s+([\d.]+): ([^:]+): (.*)', l)
    if m: ev.append((float(m[4]), m[1], m[5], m[6]))
ev.sort(key=lambda e: e[0]); end = ev[-1][0]; start = max(ev[0][0], end - span)
state = {}; since = {}; spans = collections.defaultdict(list); count = collections.defaultdict(collections.Counter); reasons = collections.Counter(); pcs = collections.Counter()
def turn(v, s, t):
    if v in state: spans[v].append((since[v], t, state[v]))
    state[v], since[v] = s, t
for t, comm, kind, a in ev:
    if kind == 'sched_switch':
        m = re.search(r'prev_comm=(\S+) .*prev_state=(\S+) ==> next_comm=(\S+)', a)
        if not m: continue
        if m[1].startswith('crosvm_vcpu'): turn(m[1], 'preempted' if m[2][0] == 'R' else 'disk/lock' if m[2][0] == 'D' else 'idle', t)
        if m[3].startswith('crosvm_vcpu'): turn(m[3], 'run', t)
    elif t >= start:
        count[int((t - start) / step)][kind] += 1
        if kind == 'kvm_userspace_exit': reasons[a.split('(')[0].replace('reason KVM_EXIT_', '').strip()] += 1
        if kind == 'kvm_guest_fault': pcs[re.search(r'pc (\S+)', a)[1]] += 1
for v in list(state): turn(v, 'end', end)
n = len(spans); print(f'{f}: {end - ev[0][0]:.1f} s recorded, {n} processors; last {end - start:.2f} s, times in ms before the end')
print('  before   run  preempted disk/lock  busiest | faults unmaps waits exits')
for i in range(int((end - start) / step + 0.999)):
    a = start + i * step; b = min(a + step, end); tot = collections.Counter(); most = 0
    for v, s in spans.items():
        r = 0
        for x, y, k in s:
            o = min(y, b) - max(x, a)
            if o > 0: tot[k] += o; r += o if k == 'run' else 0
        most = max(most, r / (b - a))
    c = count[i]; w = (b - a) * n
    print(f"  {-(end-a)*1e3:6.0f}  {tot['run']/w:4.0%} {tot['preempted']/w:8.0%} {tot['disk/lock']/w:9.0%}  {most:7.0%} | {c['kvm_guest_fault']:6} {c['kvm_unmap_hva_range']:6} {c['kvm_wfx_arm64']:5} {c['kvm_userspace_exit']:5}")
print('  exits:', dict(reasons.most_common(4)), ' fault places:', pcs.most_common(4))
