#!/usr/bin/env python3
"""Moves made-up fingers on the VM's touchpad through QMP, for testing without a hand.
  fingers.py QMP_SOCKET scroll|pinch|swipe3|swipe4 DX DY [SECONDS]      DX, DY: part of the trackpad's size, e.g. 0 -0.4"""
import json, socket, sys, time
s = socket.socket(socket.AF_UNIX); s.connect(sys.argv[1]); f = s.makefile('rw'); f.readline()
def q(cmd, **a):
    f.write(json.dumps({'execute': cmd, 'arguments': a}) + '\n'); f.flush()
    while True:
        r = json.loads(f.readline())
        if 'error' in r: sys.exit(r['error']['desc'])
        if 'return' in r: return
q('qmp_capabilities'); kind, dx, dy = sys.argv[2], float(sys.argv[3]), float(sys.argv[4]); secs = float(sys.argv[5]) if len(sys.argv) > 5 else .25
n = {'scroll': 2, 'pinch': 2, 'swipe3': 3, 'swipe4': 4}[kind]; base = int(time.time() * 10) % 30000
def mtt(t, slot, **k): return {'type': 'mtt', 'data': {'type': t, 'slot': slot, 'tracking-id': k.get('id', base + slot), 'axis': k.get('axis', 'x'), 'value': k.get('value', 0)}}
def at(i, p):
    if kind == 'pinch':      # DX > 0 spreads the fingers, DX < 0 closes them
        return .5 + (i - .5) * (.12 + abs(dx) * (p if dx > 0 else 1 - p)), .5
    return .5 + (i - (n - 1) / 2) * .14 + dx * (p - .5), .5 + dy * (p - .5)
steps = max(4, int(secs * 120))
for k in range(steps + 1):
    e = []
    for i in range(n):
        x, y = at(i, k / steps); e += ([mtt('begin', i)] if k == 0 else []) + [mtt('data', i, axis='x', value=int(x * 32767)), mtt('data', i, axis='y', value=int(y * 32767))]
    q('input-send-event', events=e); time.sleep(secs / steps)
q('input-send-event', events=[mtt('end', i, id=-1) for i in range(n)])
