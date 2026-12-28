#!/usr/bin/env python3
"""Tiny QMP input helper for a running VM (VM_NAME, default "chromeos").
Usage:
  qmp_input.py move DX DY
  qmp_input.py click [button]   (button: left|right|middle, default left; uses current cursor pos)
  qmp_input.py key QCODE [QCODE...]  (press+release sequence)
  qmp_input.py hmp CMD...
"""
import json, os, socket, sys, time

SOCK = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "run", os.environ.get("VM_NAME", "chromeos") + "-qmp.sock")

def connect():
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(8)
    s.connect(SOCK)
    f = s.makefile("rwb", buffering=0)
    def read():
        line = f.readline()
        if not line:
            raise RuntimeError("qmp closed")
        return json.loads(line)
    read()  # greeting
    f.write(b'{"execute":"qmp_capabilities"}\n')
    while True:
        m = read()
        if m.get("return") == {} or "return" in m:
            break
    return s, f, read

def cmd(f, read, obj):
    f.write((json.dumps(obj) + "\n").encode())
    while True:
        m = read()
        if "event" in m:
            continue
        return m

class Input:
    def __init__(self):
        self.s, self.f, self.read = connect()
    def send(self, events):
        r = cmd(self.f, self.read, {"execute": "input-send-event", "arguments": {"events": events}})
        if "error" in r:
            print("ERROR", r["error"], file=sys.stderr)
        return r
    def move_rel(self, dx, dy):
        evs = []
        if dx: evs.append({"type": "rel", "data": {"axis": "x", "value": dx}})
        if dy: evs.append({"type": "rel", "data": {"axis": "y", "value": dy}})
        return self.send(evs)
    def move_abs(self, x, y, w=1280, h=800):
        # QEMU abs pointer uses 0..0x7fff (or 0..max) coordinates
        def sc(v, d):
            return int(v * 0x7fff // d)
        evs = [
            {"type": "abs", "data": {"axis": "x", "value": sc(x, w)}},
            {"type": "abs", "data": {"axis": "y", "value": sc(y, h)}},
        ]
        return self.send(evs)
    def button(self, down=True, button="left"):
        return self.send([{"type": "btn", "data": {"down": bool(down), "button": button}}])
    def key(self, qcode, down=None):
        seq = []
        if down is None:
            seq = [{"type": "key", "data": {"down": True, "key": {"type": "qcode", "data": qcode}}},
                   {"type": "key", "data": {"down": False, "key": {"type": "qcode", "data": qcode}}}]
        else:
            seq = [{"type": "key", "data": {"down": bool(down), "key": {"type": "qcode", "data": qcode}}}]
        return self.send(seq)

def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 1
    op = sys.argv[1]
    inp = Input()
    if op == "move":
        print(inp.move_rel(int(sys.argv[2]), int(sys.argv[3])))
    elif op == "moveabs":
        print(inp.move_abs(int(sys.argv[2]), int(sys.argv[3])))
    elif op == "click":
        btn = sys.argv[2] if len(sys.argv) > 2 else "left"
        print(inp.button(True, btn)); time.sleep(0.08); print(inp.button(False, btn))
    elif op == "key":
        for q in sys.argv[2:]:
            print(inp.key(q)); time.sleep(0.1)
    elif op == "seq":
        # args: tokens: key:qcode, sleep:ms, down:qcode, up:qcode, move:dx:dy, moveabs:x:y, click, rclick
        import time as _t
        for tok in sys.argv[2:]:
            p = tok.split(":")
            if p[0] == "key":
                print(inp.key(p[1]))
            elif p[0] == "down":
                print(inp.key(p[1], True))
            elif p[0] == "up":
                print(inp.key(p[1], False))
            elif p[0] == "sleep":
                _t.sleep(int(p[1]) / 1000.0)
            elif p[0] == "move":
                print(inp.move_rel(int(p[1]), int(p[2])))
            elif p[0] == "moveabs":
                print(inp.move_abs(int(p[1]), int(p[2])))
            elif p[0] == "click":
                inp.button(True, "left"); _t.sleep(0.08); inp.button(False, "left")
            elif p[0] == "rclick":
                inp.button(True, "right"); _t.sleep(0.08); inp.button(False, "right")
    elif op == "hmp":
        s, f, read = connect()
        f.write(("human-monitor-command\n").encode())
        read()
        f.write(('{"execute":"human-monitor-command","arguments":{"command-line":' + json.dumps(" ".join(sys.argv[2:])) + '}}\n').encode())
        while True:
            m = read()
            if "return" in m or "error" in m:
                print(m)
                break
    return 0

if __name__ == "__main__":
    sys.exit(main())
