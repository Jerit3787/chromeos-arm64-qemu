#!/usr/bin/env python3
"""Bridge QEMU unix serial socket <-> log file + control unix socket (bidirectional)."""
import os, socket, select, sys, time

sock_path, log_path, ctl_path = sys.argv[1:4]
while not os.path.exists(sock_path):
    time.sleep(0.05)
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
for _ in range(200):
    try:
        s.connect(sock_path)
        break
    except Exception:
        time.sleep(0.05)
else:
    sys.exit("cannot connect to " + sock_path)

logf = open(log_path, "ab", buffering=0)
try:
    os.unlink(ctl_path)
except FileNotFoundError:
    pass
ctl = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
ctl.bind(ctl_path)
ctl.listen(16)
ctl.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
clients = []

while True:
    r, _, _ = select.select([s, ctl] + clients, [], [])
    for x in r:
        if x is s:
            try:
                data = s.recv(65536)
            except Exception:
                data = b""
            if not data:
                sys.exit(0)
            logf.write(data)
            for c in list(clients):
                try:
                    c.sendall(data)
                except Exception:
                    clients.remove(c)
        elif x is ctl:
            c, _ = ctl.accept()
            clients.append(c)
        else:
            try:
                data = x.recv(65536)
            except Exception:
                data = b""
            if not data:
                clients.remove(x)
                continue
            try:
                s.sendall(data)
            except Exception:
                pass
