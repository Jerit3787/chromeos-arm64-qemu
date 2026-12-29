#!/usr/bin/env python3
"""gpu-enc-check.py FILE.h264 WxH PICTURES, on the Mac: are the pictures that gpu-enc made complete, in order and without wrong spots?"""
import subprocess, sys
import numpy as np

name, (w, h), n = sys.argv[1], map(int, sys.argv[2].split("x")), int(sys.argv[3])
raw = subprocess.run(["ffmpeg", "-v", "error", "-i", name, "-vf", "scale=in_range=tv:in_color_matrix=bt601:flags=neighbor,format=rgb24", "-fps_mode", "passthrough", "-f", "rawvideo", "-"], capture_output=True).stdout
pics = np.frombuffer(raw, np.uint8).reshape(-1, h, w, 3)
y, x = np.mgrid[0:8, 0:8]
def want(i):
    q = i * 37 + y * 88 + x * 53
    return np.stack([40 + q % 170, 40 + q * 7 % 170, 40 + q * 13 % 170], -1)
bad = off = spots = 0
for i, p in enumerate(pics):
    err = 0
    for a in range(8):
        for b in range(8):   # leave out the edges, where the encoder mixes colors
            block = p[a * h // 8 + 12:(a + 1) * h // 8 - 12, b * w // 8 + 12:(b + 1) * w // 8 - 12].astype(int)
            e = np.abs(block - want(i)[a, b]).max(-1)
            err = max(err, float(np.median(e))); spots = max(spots, int((e > 40).sum()))
    off = max(off, err); bad += err > 16
print(f"{name.split('/')[-1]}: {len(pics)} of {n} pictures, {bad} wrong, colors off by {off:.0f} at most, {spots} odd pixels in the worst block")
sys.exit(len(pics) != n or bad > 0 or spots > 0)
