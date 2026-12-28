#!/usr/bin/env python3
"""End-to-end check that virtio-gpu host blobs are really visible to an HVF guest.

Boots a tiny bare-metal guest (stub.S) next to virtio-gpu-gl-pci, drives the
device through QEMU's qtest socket, maps Venus shared-memory blobs into the
hostmem BAR and compares the guest CPU's view with QEMU's own view.

  QEMU_BIN=... ./test_hostmem_map.py            # all tests
A Cocoa window appears briefly for each test. No disk image is used.
"""
import os, shutil, socket, struct, subprocess, sys, tempfile, time, unittest

HERE = os.path.dirname(os.path.abspath(__file__))
P = os.environ.get("GPU_PREFIX", "/private/tmp/gpu-build/prefix")
QEMU = os.environ.get("QEMU_BIN", P + "/bin/qemu-system-aarch64")
MBOX, RING, BUF = 0x40200000, 0x40300000, 0x40400000
ECAM, MMIO, HOSTMEM = 0x3F000000, 0x10000000, 0x20000000
OK_NODATA, OK_MAP_INFO, ERR_UNSPEC = 0x1100, 0x1106, 0x1200


def build_stub(d):
    llvm = os.environ.get("LLVM", "/opt/homebrew/opt/llvm/bin")
    o, b = d + "/stub.o", d + "/stub.bin"
    subprocess.check_call([llvm + "/clang", "-target", "aarch64-none-elf", "-c",
                           HERE + "/stub.S", "-o", o])
    subprocess.check_call([llvm + "/llvm-objcopy", "-O", "binary", o, b])
    return b


class VM:
    def __init__(self, accel, display="cocoa,gl=es"):
        self.d = tempfile.mkdtemp(prefix="hm", dir="/tmp")
        self.log = open(self.d + "/qemu.log", "w+")
        env = dict(os.environ, DYLD_FRAMEWORK_PATH=P + "/Frameworks",
                   DYLD_LIBRARY_PATH=P + "/lib", ANGLE_DEFAULT_PLATFORM="metal",
                   VK_DRIVER_FILES=P + "/share/vulkan/icd.d/MoltenVK_icd.json",
                   VIRGL_LOG_FILE=self.d + "/virgl.log")
        self.f = None
        self.p = subprocess.Popen(
            [QEMU, "-L", P + "/share/qemu", "-name", "hostmem-test",
             "-M", "virt,virtualization=on,highmem-ecam=off", "-accel", accel,
             "-cpu", "host,pauth=off", "-m", "256M", "-vga", "none", "-nic", "none",
             "-device", "virtio-gpu-gl-pci,addr=2,venus=on,blob=on,hostmem=64M",
             "-display", display, "-serial", "none", "-monitor", "none",
             "-device", "loader,file=%s,addr=0x40100000,cpu-num=0,force-raw=on"
             % build_stub(self.d),
             "-qtest", "unix:%s/qt,server=on,wait=off" % self.d,
             "-qtest-log", "/dev/null",
             "-qmp", "unix:%s/qmp,server=on,wait=off" % self.d],
            env=env, stdout=self.log, stderr=subprocess.STDOUT)
        self.s = socket.socket(socket.AF_UNIX)
        self.s.settimeout(15)
        for _ in range(100):
            try:
                self.s.connect(self.d + "/qt")
                break
            except OSError:
                if self.p.poll() is not None:
                    out = self.output()
                    self.close()
                    raise AssertionError("QEMU did not start:\n" + out)
                time.sleep(0.1)
        self.f = self.s.makefile("rw", newline="\n")
        self.req = 0
        self.idx = 0
        self.init_gpu()

    def output(self):
        self.log.flush()
        self.log.seek(0)
        return self.log.read()

    def close(self):
        if self.p.poll() is None:
            self.p.terminate()
            try:
                self.p.wait(5)
            except subprocess.TimeoutExpired:
                self.p.kill()
                self.p.wait()
        if self.f:
            self.f.close()
        self.s.close()
        self.log.close()
        shutil.rmtree(self.d, ignore_errors=True)

    # --- QEMU's view of guest physical memory
    def cmd(self, *a):
        try:
            self.f.write(" ".join(hex(x) if isinstance(x, int) else x for x in a) + "\n")
            self.f.flush()
            while True:
                r = self.f.readline()
                if not r:
                    raise OSError("closed")
                if not r.startswith("IRQ"):
                    break
        except OSError:
            try:
                self.p.wait(5)
            except subprocess.TimeoutExpired:
                pass
            raise AssertionError("QEMU died (exit %s):\n%s" % (self.p.poll(), self.output()))
        assert r.startswith("OK"), r
        r = r.split()
        return int(r[1], 16) if len(r) > 1 else 0

    def r(self, a, n="l"): return self.cmd("read" + n, a)
    def w(self, a, v, n="l"): self.cmd("write" + n, a, v)
    def wmem(self, a, b): self.cmd("write", a, len(b), "0x" + b.hex())

    # --- the guest CPU's view
    def guest(self, op, addr, val=0):
        self.w(MBOX + 8, op)
        self.w(MBOX + 16, addr, "q")
        self.w(MBOX + 24, val)
        self.req += 1
        self.w(MBOX, self.req)
        end = time.time() + 5
        while self.r(MBOX + 4) != self.req:
            if time.time() > end:
                raise AssertionError("guest CPU stuck accessing 0x%x\n%s" % (addr, self.output()))
        return self.r(MBOX + 24)

    def guest_read(self, a): return self.guest(1, a)
    def guest_write(self, a, v): self.guest(2, a, v)

    # --- minimal virtio-gpu driver
    def init_gpu(self):
        c = ECAM + (2 << 15)
        assert self.r(c) == 0x10501AF4, "no virtio-gpu"
        bars, nxt, i = {}, MMIO, 0
        while i < 6:
            off = c + 0x10 + 4 * i
            lo = self.r(off)
            self.w(off, 0xFFFFFFFF)
            size = -(self.r(off) & ~0xF) & 0xFFFFFFFF
            is64 = lo & 6 == 4
            if size:
                if size == 64 << 20:
                    base = HOSTMEM
                else:
                    nxt = (nxt + size - 1) & -size
                    base, nxt = nxt, nxt + size
                bars[i] = base
                self.w(off, base)
                if is64:
                    self.w(off + 4, 0)
            i += 2 if is64 else 1
        assert HOSTMEM in bars.values(), "hostmem BAR not found"
        self.w(c + 4, 6, "w")
        cap, cfg = self.r(c + 0x34, "b"), {}
        while cap:
            if self.r(c + cap, "b") == 9:
                t = self.r(c + cap + 3, "b")
                if t in (1, 2):
                    cfg[t] = bars[self.r(c + cap + 4, "b")] + self.r(c + cap + 8)
                if t == 2:
                    self.mult = self.r(c + cap + 16)
            cap = self.r(c + cap + 1, "b")
        cc = cfg[1]
        for s in (0, 1, 3):
            self.w(cc + 20, s, "b")
        for sel, feat in ((0, 0b11001), (1, 1)):  # VIRGL|BLOB|CONTEXT_INIT, VERSION_1
            self.w(cc, sel)
            assert self.r(cc + 4) & feat == feat, "missing features"
            self.w(cc + 8, sel)
            self.w(cc + 12, feat)
        self.w(cc + 20, 11, "b")
        assert self.r(cc + 20, "b") & 8
        self.w(cc + 22, 0, "w")
        self.w(cc + 24, 16, "w")
        for o, a in ((32, RING), (40, RING + 0x1000), (48, RING + 0x2000)):
            self.w(cc + o, a)
            self.w(cc + o + 4, 0)
        self.notify = cfg[2] + self.r(cc + 30, "w") * self.mult
        self.w(cc + 28, 1, "w")
        self.w(cc + 20, 15, "b")
        name = b"test"
        assert self.gpu(0x200, struct.pack("<II64s", 4, 4, name)) == OK_NODATA, "no Venus ctx"

    def gpu(self, typ, body, fence=False, ctx=1):
        b = struct.pack("<IIQIB3x", typ, fence, self.idx + 1 if fence else 0, ctx, 0) + body
        self.wmem(BUF, b)
        self.wmem(BUF + 0x1000, bytes(64))
        self.wmem(RING, struct.pack("<QIHHQIHH", BUF, len(b), 1, 1, BUF + 0x1000, 64, 2, 0))
        self.w(RING + 0x1000 + 4 + 2 * (self.idx % 16), 0, "w")
        self.idx += 1
        self.w(RING + 0x1002, self.idx, "w")
        self.w(self.notify, 0, "w")
        end = time.time() + 10
        while self.r(RING + 0x2002, "w") != self.idx:
            assert time.time() < end, "GPU command 0x%x timed out\n%s" % (typ, self.output())
            time.sleep(0.005)
        return self.r(BUF + 0x1000)

    def create_blob(self, rid, size):
        r = self.gpu(0x10C, struct.pack("<IIIIQQ", rid, 2, 1, 0, 0, size))
        assert r == OK_NODATA, "create blob: 0x%x\n%s" % (r, self.output())
        assert self.gpu(0x202, struct.pack("<II", rid, 0)) == OK_NODATA

    def map_blob(self, rid, off): return self.gpu(0x208, struct.pack("<IIQ", rid, 0, off))
    def unmap_blob(self, rid): return self.gpu(0x209, struct.pack("<II", rid, 0))


class HostmemMap(unittest.TestCase):
    accel4k = "hvf,ipa-granule-size=0x1000"

    def vm(self, accel):
        v = VM(accel)
        self.addCleanup(v.close)
        return v

    def check_shared(self, v, addr, tag):
        v.guest_write(addr, tag)
        self.assertEqual(hex(v.r(addr)), hex(tag), "host does not see the guest's write")
        v.w(addr, tag ^ 0xFFFF)
        self.assertEqual(hex(v.guest_read(addr)), hex(tag ^ 0xFFFF),
                         "guest does not see the host's write")

    def test_aligned_blob_is_shared_with_guest(self):
        v = self.vm("hvf")
        v.create_blob(1, 0x10000)
        self.assertEqual(hex(v.map_blob(1, 0)), hex(OK_MAP_INFO))
        self.check_shared(v, HOSTMEM + 0x8000, 0x11112222)

    def test_remap_after_unmap_shows_new_blob(self):
        v = self.vm("hvf")
        v.create_blob(1, 0x10000)
        v.create_blob(2, 0x10000)
        self.assertEqual(hex(v.map_blob(1, 0)), hex(OK_MAP_INFO))
        self.check_shared(v, HOSTMEM, 0x11112222)
        self.assertEqual(hex(v.unmap_blob(1)), hex(OK_NODATA))
        self.assertEqual(hex(v.map_blob(2, 0)), hex(OK_MAP_INFO))
        self.assertEqual(hex(v.guest_read(HOSTMEM)), "0x0", "stale data from the old blob")
        self.check_shared(v, HOSTMEM, 0x33334444)

    def test_4k_blobs_with_4k_granule(self):
        v = self.vm(self.accel4k)
        for rid, off in ((1, 0x1000), (2, 0x2000), (3, 0x7000)):
            v.create_blob(rid, 0x1000)
            self.assertEqual(hex(v.map_blob(rid, off)), hex(OK_MAP_INFO))
        for rid, off in ((1, 0x1000), (2, 0x2000), (3, 0x7000)):
            self.check_shared(v, HOSTMEM + off, 0x55550000 + rid)
        self.assertEqual(hex(v.unmap_blob(2)), hex(OK_NODATA))
        self.check_shared(v, HOSTMEM + 0x1000, 0x66660001)

    def test_misaligned_blob_with_default_granule_is_refused(self):
        v = self.vm("hvf")
        v.create_blob(1, 0x1000)
        self.assertEqual(hex(v.map_blob(1, 0x1000)), hex(ERR_UNSPEC))
        v.create_blob(2, 0x10000)
        self.assertEqual(hex(v.map_blob(2, 0x10000)), hex(OK_MAP_INFO))
        self.check_shared(v, HOSTMEM + 0x10000, 0x77778888)

    def test_bad_granule_is_rejected(self):
        for bad in ("0x3000", "0x10000"):
            r = subprocess.run([QEMU, "-M", "virt", "-accel", "hvf,ipa-granule-size=" + bad,
                                "-cpu", "host", "-display", "none", "-S"],
                               env=dict(os.environ, DYLD_FRAMEWORK_PATH=P + "/Frameworks",
                                        DYLD_LIBRARY_PATH=P + "/lib"),
                               capture_output=True, text=True, timeout=10)
            self.assertEqual(r.returncode, 1, r.stderr)
            self.assertIn("ipa-granule-size must be", r.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=2)
