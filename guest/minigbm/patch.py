#!/usr/bin/env python3
"""Make ChromeOS's minigbm allocate NV12 and YV12 images on virtio-gpu hosts without GBM (macOS).

usage: patch.py libminigbm.so.1.0.0 patched.so

translate_format() returns the format that the host gets. Two private numbers, which only a virglrenderer
with "split YUV" knows, replace VIRGL_FORMAT_NV12 (166 -> 309) and VIRGL_FORMAT_YV12 (163 -> 310).
On other hosts, these formats are made as they were before: in one 8 bit wide image, or not at all.

Android asks for YVU420 + LINEAR (HAL_PIXEL_FORMAT_YV12), and Chrome imports such a buffer as YVU420. minigbm knows
the format on every GPU except virtio-gpu, where it only adds uses to an entry that isn't there. Android got buffers
of size 0 then: apps that decode video themselves (TikTok) stayed blank. With only that repaired, Chrome refused the buffers and the whole screen went black. The patched library
adds the entry, and gbm_bo_create() makes every YVU420 buffer as YVU420_ANDROID (it did so only with LINEAR): the
layout of plain YVU420 isn't what the host's images have.

Android asks for NV12 + SCANOUT when a decoded video goes to a window of its own (SurfaceView). No NV12 can be scanned out
here. minigbm's virgl part drops the use then, but only for its own users; Android's requests reach gbm_bo_create() as they are, were
refused, and the Mac's decoder got no buffers. The patched function drops it. gbm_device_is_format_supported() still says no,
so Chrome doesn't try to put NV12 on the display directly.
"""
import struct, sys

def mov_w0(n): return struct.pack("<I", 0x52800000 | n << 5)
RET = struct.pack("<I", 0xd65f03c0)

data = open(sys.argv[1], "rb").read()
for old, new in ((166, 309), (163, 310)):
    a, b = mov_w0(old) + RET, mov_w0(new) + RET
    if data.count(b) == 1 and not data.count(a):
        continue
    if data.count(a) != 1:
        sys.exit(f"{sys.argv[1]}: expected one place that returns {old}, found {data.count(a)}")
    data = data.replace(a, b)

# In virgl_init(): drv_modify_combination(drv, YVU420, &LINEAR_METADATA, camera and video uses)
#               -> drv_add_combination(drv, YVU420, &LINEAR_METADATA, BO_USE_TEXTURE_MASK | camera and video uses), as YVU420_ANDROID has
OLD = (0x528acb21, 0x910063e2, 0xaa1303e0, 0x72a64621, 0x528c1803, 0xfd000fe8, 0xf90013ff)
NEW = (0x528acb21, 0x9100a3e2, 0xaa1303e0, 0x72a64621, 0x528fde03, 0x72a00063, 0xd503201f)   # x2: the same metadata, from the call before
ADD = (0xd10103ff, 0xa9037bfd, 0x9100c3fd, 0xb00000c8)   # how drv_add_combination() starts; it's 0x138 before drv_modify_combination()
old, new = struct.pack("<7I", *OLD), struct.pack("<7I", *NEW)
if new not in data:
    at = data.find(old)
    if at < 0 or data.find(old, at + 4) >= 0:
        sys.exit(f"{sys.argv[1]}: virgl_init() isn't the one this was written for")
    call = at + len(old); insn, = struct.unpack_from("<I", data, call)
    add = call + (((insn & 0x3ffffff) ^ 0x2000000) - 0x2000000) * 4 - 0x138
    if insn >> 26 != 0x25 or struct.unpack_from("<4I", data, add) != ADD:
        sys.exit(f"{sys.argv[1]}: can't find drv_add_combination()")
    data = data[:at] + new + struct.pack("<I", 0x94000000 | (((add - call) // 4) & 0x3ffffff)) + data[call + 4:]

# gbm_bo_create() from its start to where it restores the registers, with two changes:
#   if (format == YVU420 && usage & LINEAR) format = YVU420_ANDROID;  ->  without the LINEAR
#   if (format == NV12) usage &= ~SCANOUT;                            ->  new, before the check
OLD = (0x528000c8, 0x6a24011f, 0x54000061, 0xaa1f03e0, 0xd65f03c0, 0xa9bc7bfd, 0xf9000bf7, 0xa90257f6, 0xa9034ff4,
       0x910003fd, 0xaa0003f6, 0x2a0403e0, 0x2a0303f4, 0x2a0103f5, 0x2a0203f3, 0x2a0403f7, 0x97fff949, 0xf94002c8,
       0xaa0003e2, 0x2a1403e1, 0xaa0803e0, 0x9400029b, 0xb4000400, 0x52800020, 0x52800501, 0x94002057, 0xb4000380,
       0x52872729, 0x528acb2a, 0x2a1703e8, 0x721c02ff, 0x72a6e729, 0x72a6462a, 0xf9000016, 0x1a890149, 0x6b0a029f,
       0xf94002d6, 0xb9001014, 0xaa0003f7, 0x2a0803e0, 0x1a940134, 0x97fff930, 0xaa0003e4, 0xaa1603e0, 0x2a1503e1,
       0x2a1303e2, 0x2a1403e3, 0x940002b0, 0xaa0003e8, 0xaa1703e0, 0xf90006e8, 0xb5000068, 0x94002038, 0xaa1f03e0)
NEW = (0x528000c8, 0x6a24011f, 0x54000061, 0xaa1f03e0, 0xd65f03c0, 0xa9bc7bfd, 0xf9000bf7, 0xa90257f6, 0xa9034ff4,
       0x910003fd, 0xaa0003f6, 0x2a0303f4, 0x2a0103f5, 0x2a0203f3, 0x528ac9c9, 0x72a64629, 0x6b09007f, 0x121f7888,
       0x1a840100, 0x97fff946, 0xaa0003f7, 0xaa0003e2, 0x2a1403e1, 0xf94002c0, 0x94000298, 0xb40003a0, 0x52800020,
       0x52800501, 0x94002054, 0xb4000320, 0xf9000016, 0xb9001014, 0x52872729, 0x72a6e729, 0x528acb2a, 0x72a6462a,
       0x6b0a029f, 0x1a940123, 0xaa0003f4, 0xf94002c0, 0x2a1503e1, 0x2a1303e2, 0xaa1703e4, 0x940002b4, 0xaa0003e8,
       0xaa1403e0, 0xf9000688, 0xb50000e8, 0x9400203c, 0xaa1f03e0, 0xd503201f, 0xd503201f, 0xd503201f, 0xd503201f)
def is_call(insn): return insn >> 26 == 0x25
def target(insn, i): return i + ((insn & 0x3ffffff) ^ 0x2000000) - 0x2000000
def places(code):
    """Where the code is, and what its calls call: the functions around it move from version to version."""
    n = next(i for i, x in enumerate(code) if is_call(x)); start = struct.pack(f"<{n}I", *code[:n]); at = data.find(start)
    while at >= 0:
        here = struct.unpack_from(f"<{len(code)}I", data, at) if at % 4 == 0 and at + 4 * len(code) <= len(data) else (); calls = {}
        if here and all(calls.setdefault(target(x, i), target(y, i)) == target(y, i) if is_call(x) and is_call(y) else x == y for i, (x, y) in enumerate(zip(code, here))):
            yield at, calls
        at = data.find(start, at + 4)
first = OLD[:34] + (0xd503201f,) + OLD[35:]                       # as an earlier version of this script left it
if not list(places(NEW)):
    found = list(places(OLD)) + list(places(first))
    if len(found) != 1:
        sys.exit(f"{sys.argv[1]}: gbm_bo_create() isn't the one this was written for")
    (at, calls), = found
    code = [0x94000000 | (calls[target(x, i)] - i) & 0x3ffffff if is_call(x) else x for i, x in enumerate(NEW)]
    data = data[:at] + struct.pack(f"<{len(code)}I", *code) + data[at + 4 * len(code):]
open(sys.argv[2], "wb").write(data)
