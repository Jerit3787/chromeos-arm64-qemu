#!/usr/bin/env python3
"""Checks what the Cocoa window really shows for virtio-gpu scanouts.

Captures only the test VM's own window (needs Screen Recording permission).
  QEMU_BIN=... ./test_scanout.py
"""
import base64, json, os, socket, struct, subprocess, time, unittest
from test_hostmem_map import VM, HERE, OK_NODATA, BUF

BACKING = 0x44000000
# The window starts at 640x480 pixels and keeps that size with zoom-to-fit
BIG, SMALL = (1280, 960), (320, 240)
RED, GREEN, BLUE, WHITE = "red", "green", "blue", "white"
PIX = {RED: b"\0\0\xff\xff", GREEN: b"\0\xff\0\xff", BLUE: b"\xff\0\0\xff", WHITE: b"\xff" * 4}
QUADS = [RED, GREEN, BLUE, WHITE]  # top-left, top-right, bottom-left, bottom-right
BIND_RT, BIND_SCANOUT = 1 << 1, 1 << 18
SRC = 1000


class ScanoutVM(VM):
    virgl_ctx = False
    w_, h_ = BIG

    def ok(self, typ, body, reply=OK_NODATA, **kw):
        r = self.gpu(typ, body, **kw)
        assert r == reply, "command 0x%x: 0x%x\n%s" % (typ, r, self.output())

    def load_backing(self, pix=PIX):
        top = pix[RED] * (self.w_ // 2) + pix[GREEN] * (self.w_ // 2)
        bot = pix[BLUE] * (self.w_ // 2) + pix[WHITE] * (self.w_ // 2)
        img = top * (self.h_ // 2) + bot * (self.h_ // 2)
        for o in range(0, len(img), 1 << 16):
            c = img[o:o + (1 << 16)]
            self.cmd("b64write", BACKING + o, len(c), base64.b64encode(c).decode())

    def create(self, rid, metal):
        if metal:
            return self.create_metal(rid)
        self.ok(0x101, struct.pack("<4I", rid, 2, self.w_, self.h_))
        self.upload(rid)

    def upload(self, rid, bpp=4):
        self.ok(0x106, struct.pack("<IIQII", rid, 1, BACKING, self.w_ * self.h_ * bpp, 0))
        self.ok(0x105, struct.pack("<4IQII", 0, 0, self.w_, self.h_, 0, rid, 0))

    def create_metal(self, rid):
        """Only SCANOUT-bound 3D resources get a Metal texture. Fill it on the GPU, as guests do."""
        if not self.virgl_ctx:
            self.virgl_ctx = True
            self.ok(0x204, struct.pack("<12I", SRC, 2, 2, BIND_RT, self.w_, self.h_, 1, 1, 0, 0, 0, 0))
            self.upload(SRC)
            self.ok(0x200, struct.pack("<II64s", 4, 2, b"gl"), ctx=2)
            self.ok(0x202, struct.pack("<II", SRC, 0), ctx=2)
            self.submit(28, 1)  # CREATE_SUB_CTX
            self.submit(29, 1)  # SET_SUB_CTX
        self.ok(0x204, struct.pack("<12I", rid, 2, 2, BIND_RT | BIND_SCANOUT, self.w_, self.h_, 1, 1, 0, 0, 0, 0))
        self.ok(0x202, struct.pack("<II", rid, 0), ctx=2)
        self.submit(17, rid, 0, 0, 0, 0, SRC, 0, 0, 0, 0, self.w_, self.h_, 1)  # RESOURCE_COPY_REGION

    def submit(self, op, *args):
        cmd = struct.pack("<%dI" % (len(args) + 1), op | len(args) << 16, *args)
        self.ok(0x207, struct.pack("<II", len(cmd), 0) + cmd, ctx=2, fence=True)

    def scanout(self, rid):
        self.ok(0x103, struct.pack("<6I", 0, 0, self.w_, self.h_, 0, rid))
        if rid:
            self.ok(0x104, struct.pack("<6I", 0, 0, self.w_, self.h_, rid, 0))

    def disable_blob_scanout(self):
        self.ok(0x10D, struct.pack("<6I4I8I", 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, *[0] * 8))

    def qmp(self, cmd, **args):
        s = socket.socket(socket.AF_UNIX)
        s.settimeout(10)
        s.connect(self.d + "/qmp")
        with s, s.makefile("rw") as f:
            f.readline()
            for c in ({"execute": "qmp_capabilities"}, {"execute": cmd, "arguments": args}):
                f.write(json.dumps(c) + "\n")
                f.flush()
                while True:
                    r = json.loads(f.readline())
                    if "event" not in r:
                        break
            return r

    def window(self):
        """Window content as (width, height, pixel(x, y) -> (r, g, b))."""
        tool = self.d + "/winid"
        if not os.path.exists(tool):
            subprocess.check_call(["clang", HERE + "/winid.c", "-o", tool,
                                   "-framework", "ApplicationServices"])
        wid = subprocess.check_output([tool, str(self.p.pid)], text=True).strip()
        png, bmp = self.d + "/w.png", self.d + "/w.bmp"
        subprocess.check_call(["screencapture", "-x", "-o", "-l" + wid, png])
        subprocess.check_call(["sips", "-s", "format", "bmp", png, "--out", bmp],
                              stdout=subprocess.DEVNULL)
        with open(bmp, "rb") as f:
            b = f.read()
        off, w, h, bpp = struct.unpack_from("<I", b, 10)[0], *struct.unpack_from("<ii", b, 18), \
            struct.unpack_from("<H", b, 28)[0] // 8
        stride = (w * bpp + 3) & ~3
        ch = w * self.h_ // self.w_  # content height; the rest is the title bar

        def pixel(x, y):
            y += abs(h) - ch
            row = (h - 1 - y) if h > 0 else y
            p = off + row * stride + x * bpp
            return b[p + 2], b[p + 1], b[p]
        return w, ch, pixel


def name(rgb):
    hi = [c > 150 for c in rgb]
    return {(1, 1, 1): WHITE, (1, 0, 0): RED, (0, 1, 0): GREEN, (0, 0, 1): BLUE,
            (0, 0, 0): "black"}.get(tuple(map(int, hi)), str(rgb))


class Scanout(unittest.TestCase):
    def vm(self, zoom=False, size=BIG):
        v = ScanoutVM("hvf", "cocoa,gl=es" + (",zoom-to-fit=on" if zoom else ""))
        self.addCleanup(v.close)
        v.w_, v.h_ = size
        v.load_backing()
        return v

    def assertShows(self, v, want):
        end = time.time() + 4
        while True:
            w, h, px = v.window()
            # near the outer corners and near the centre of the window
            got = [name(px(int(w * x), int(h * y))) for y in (.06, .44, .56, .94)
                   for x in (.06, .44, .56, .94)]
            if got == want or time.time() > end:
                break
            time.sleep(0.3)
        keep = os.environ.get("KEEP_SHOTS")
        if keep:
            subprocess.call(["cp", v.d + "/w.png", "%s/%s.png" % (keep, self.id().split(".")[-1])])
        self.assertEqual(got, want)

    FULL = [RED, RED, GREEN, GREEN] * 2 + [BLUE, BLUE, WHITE, WHITE] * 2

    def check_fills(self, metal, zoom, size=BIG):
        v = self.vm(zoom, size)
        v.create(1, metal)
        v.scanout(1)
        self.assertShows(v, self.FULL)

    def test_gl_scanout_fills_window(self): self.check_fills(False, False)
    def test_metal_scanout_fills_window(self): self.check_fills(True, False)
    def test_gl_scanout_shrinks_to_zoomed_window(self): self.check_fills(False, True)
    def test_metal_scanout_shrinks_to_zoomed_window(self): self.check_fills(True, True)
    def test_gl_scanout_grows_to_zoomed_window(self): self.check_fills(False, True, SMALL)
    def test_metal_scanout_grows_to_zoomed_window(self): self.check_fills(True, True, SMALL)

    def change_screen(self, v):
        """AppKit sends this at some point during startup, or when the window moves."""
        subprocess.check_call(
            ["lldb", "-b", "-p", str(v.p.pid), "-o",
             "expr -l objc -- (void)[(id)[(id)[cocoaView window] delegate] performSelectorOnMainThread:"
             "@selector(windowDidChangeScreen:) withObject:nil waitUntilDone:NO]", "-o", "detach"],
            stdout=subprocess.DEVNULL)
        time.sleep(1.5)  # UI information is sent after one second without changes

    def preferred_size(self, v):
        v.ok(0x100, b"", reply=0x1101)  # GET_DISPLAY_INFO
        return v.r(BUF + 0x1000 + 32), v.r(BUF + 0x1000 + 36)

    def test_initial_window_does_not_override_configured_size(self):
        v = self.vm()
        self.change_screen(v)
        self.assertEqual(self.preferred_size(v), (1280, 800))  # virtio-gpu's default xres, yres

    def test_window_size_is_reported_once_guest_uses_display(self):
        v = self.vm(size=(1024, 768))
        v.create(1, True)
        v.scanout(1)
        time.sleep(1)
        self.change_screen(v)
        self.assertEqual(self.preferred_size(v), (1024, 768))

    def test_resizable_window_size_is_reported_at_startup(self):
        v = self.vm(zoom=True)
        self.change_screen(v)
        shown = v.window()[:2]
        self.assertIn(shown, [(640, 480), (320, 240)])  # Retina, or moved to a non-Retina display
        self.assertEqual(self.preferred_size(v), shown)

    def check_disable(self, metal):
        v = self.vm()
        v.create(1, metal)
        v.scanout(1)
        self.assertShows(v, self.FULL)
        v.disable_blob_scanout()
        self.assertShows(v, ["black"] * 16)
        v.scanout(1)
        self.assertShows(v, self.FULL)

    def test_disabled_gl_scanout_is_cleared(self): self.check_disable(False)
    def test_disabled_metal_scanout_is_cleared(self): self.check_disable(True)

    def test_screendump_refuses_gl_scanout(self):
        v = self.vm()
        v.create(1, True)
        v.scanout(1)
        r = v.qmp("screendump", filename=v.d + "/dump.ppm")
        self.assertEqual(r.get("error", {}).get("desc"), "no surface", r)
        v.scanout(0)

    def check_upload(self, fmt, bpp=4):
        """CPU upload into a resource that the host backs with a Metal texture."""
        v = self.vm()
        if bpp == 2:
            v.load_backing({RED: b"\0\xf8", GREEN: b"\xe0\7", BLUE: b"\x1f\0", WHITE: b"\xff\xff"})
        v.ok(0x204, struct.pack("<12I", 1, 2, fmt, BIND_RT | BIND_SCANOUT, v.w_, v.h_, 1, 1, 0, 0, 0, 0))
        v.upload(1, bpp)
        v.scanout(1)
        self.assertShows(v, self.FULL)

    def test_upload_to_bgra_scanout(self): self.check_upload(1)
    def test_upload_to_bgrx_scanout(self): self.check_upload(2)
    # CAMetalLayer can't have this format
    def test_upload_to_bgr565_scanout(self): self.check_upload(7, 2)

    def check_partial(self, metal):
        v = self.vm()
        v.create(1, metal)
        x, y, w, h = v.w_ // 4, 0, v.w_ // 2, v.h_ // 2  # half red, half green
        v.ok(0x103, struct.pack("<6I", x, y, w, h, 0, 1))
        v.ok(0x104, struct.pack("<6I", 0, 0, v.w_, v.h_, 1, 0))
        v.w_, v.h_ = w, h
        self.assertShows(v, [RED, RED, GREEN, GREEN] * 4)

    def test_partial_gl_scanout(self): self.check_partial(False)
    def test_partial_metal_scanout(self): self.check_partial(True)

    def test_many_flips_and_unrefs(self):
        v = self.vm()
        for i in range(200):
            v.create(i + 1, True)
            v.scanout(i + 1)
            if i:
                v.ok(0x102, struct.pack("<II", i, 0))
        self.assertShows(v, self.FULL)
        v.ok(0x102, struct.pack("<II", 200, 0))  # freed while still scanned out
        v.create(400, True)
        v.scanout(400)
        self.assertShows(v, self.FULL)


if __name__ == "__main__":
    unittest.main(verbosity=2)
