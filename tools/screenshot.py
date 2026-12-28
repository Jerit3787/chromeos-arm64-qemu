#!/usr/bin/env python3
"""Grab a screenshot from the running QEMU VM via the HMP monitor socket.

Usage: screenshot.py [name] [out.png]
Only works without GPU acceleration (run-vm.sh); with run-vm-gpu.sh use `screencapture -l<window>`.
Sends `screendump <file>.ppm` to the QEMU monitor, converts PPM -> PNG with PIL.
"""
import os
import socket
import sys
import time

NAME = sys.argv[1] if len(sys.argv) > 1 else "vm"
OUT = sys.argv[2] if len(sys.argv) > 2 else f"logs/{NAME}-screen.png"
HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOCK = os.path.join(HERE, "run", f"{NAME}-monitor.sock")
PPM = os.path.join(HERE, "logs", f"{NAME}-screen.ppm")

if not os.path.exists(SOCK):
    sys.exit(f"monitor socket not found: {SOCK}")

if os.path.exists(PPM):
    os.remove(PPM)

s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
s.settimeout(5)
s.connect(SOCK)
time.sleep(0.3)
try:
    s.recv(65536)
except socket.timeout:
    pass
s.sendall(f"screendump {PPM}\n".encode())
time.sleep(0.6)
try:
    print(s.recv(65536).decode(errors="replace"))
except socket.timeout:
    pass
s.close()

if not os.path.exists(PPM):
    sys.exit("screendump did not produce a file")

from PIL import Image
im = Image.open(PPM)
im.save(OUT)
print(f"saved {OUT} ({im.size[0]}x{im.size[1]})")
