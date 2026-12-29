#!/usr/bin/env python3
"""Tests cros-tpm the way QEMU uses it: control socket, data socket passed with SCM_RIGHTS.
Needs swtpm in PATH.  Run: python3 -m unittest -v test-cros-tpm.py, or ./test-cros-tpm.py"""
import array, hashlib, os, shutil, signal, socket, struct, subprocess, sys, tempfile, time, unittest
HERE = os.path.dirname(os.path.abspath(__file__))
BIN = os.environ.get('CROS_TPM', os.path.join(HERE, 'cros-tpm'))
GET_CAPABILITY, INIT, SHUTDOWN, GET_EST, SET_LOCALITY, SET_DATAFD, STOP, SET_BUFSIZE = 1, 2, 3, 4, 5, 0x10, 0xe, 0x11

class Vm:
    """One QEMU process: connects, powers the TPM on, and hangs up at the end."""
    def __init__(self, state):
        self.sock = os.path.join(state, 's')
        self.p = subprocess.Popen([BIN, '--state', state, '--socket', self.sock], stderr=subprocess.PIPE)
        for _ in range(100):
            if os.path.exists(self.sock) or self.p.poll() is not None: break
            time.sleep(.02)
        self.c = socket.socket(socket.AF_UNIX); self.c.settimeout(20); self.c.connect(self.sock)
        self.caps = struct.unpack('>II', self.ctrl(GET_CAPABILITY, b'', 8))
        self.d, theirs = socket.socketpair(); self.d.settimeout(20)
        self.c.sendmsg([struct.pack('>I', SET_DATAFD)], [(socket.SOL_SOCKET, socket.SCM_RIGHTS, array.array('i', [theirs.fileno()]))])
        assert self.rd(self.c, 4) == bytes(4)
        theirs.close()                                          # after the answer, as QEMU does: macOS can break a socket that is closed while on its way
        self.power_on()
    @staticmethod
    def rd(s, n):
        b = b''
        while len(b) < n:
            x = s.recv(n - len(b))
            if not x: raise EOFError
            b += x
        return b
    def ctrl(self, cmd, body, n):
        self.c.sendall(struct.pack('>I', cmd) + body); return self.rd(self.c, n)
    def power_on(self):
        assert self.ctrl(STOP, b'', 4) == bytes(4)
        r = self.ctrl(SET_BUFSIZE, struct.pack('>I', 4096), 16); assert r[:4] == bytes(4), r
        r = self.ctrl(INIT, bytes(4), 4); assert r == bytes(4), r
    def cmd(self, code, body=b'', tag=0x8001):
        self.d.sendall(struct.pack('>HII', tag, 10 + len(body), code) + body)
        h = self.rd(self.d, 10); t, n, rc = struct.unpack('>HII', h); return rc, self.rd(self.d, n - 10)
    def pcr(self, i):
        sel = bytearray(3); sel[i // 8] = 1 << (i % 8)
        rc, b = self.cmd(0x17e, struct.pack('>IHB', 1, 0xb, 3) + bytes(sel)); assert rc == 0, hex(rc)
        return b[-32:]
    def pw(self, typ, data=b''):
        rc, b = self.cmd(0x20000000, struct.pack('>H', 37) + struct.pack('<BBH', 2, typ, len(data)) + data)
        assert rc == 0 and struct.unpack('>H', b[:2])[0] == 37, (hex(rc), b[:8])
        ver, n, res = struct.unpack('<BHI', b[2:9]); root, body = b[9:41], b[41:]
        assert len(body) == n, (len(body), n)
        return res, root, body
    def close(self):
        self.c.close(); self.d.close()
        try: self.p.wait(10)
        except subprocess.TimeoutExpired: self.p.kill(); self.p.wait(); raise AssertionError('helper did not exit with QEMU')
        self.p.stderr.close()

def slurp(p):
    with open(p, 'rb') as f: return f.read()
CLEAR = 0x434c
def auth(pw): return struct.pack('>IIHBH', 9 + len(pw), 0x40000009, 0, 0, len(pw)) + pw
H = lambda b: hashlib.sha256(b).digest()
PATH = bytes(32) * 3 + H(bytes(128)) * 3           # an empty tree with 4 children per node, 2 levels
LE, HE, RS = b'L' * 32, b'H' * 32, b'R' * 32
def leaf_req(pcrs=bytes(68)):
    sched = struct.pack('<II', 5, 0xffffffff) + bytes(8 * 15)
    return struct.pack('<Q', 0) + sched + LE + HE + RS + pcrs + struct.pack('<IBB', 0, 0, 0) + PATH

class T(unittest.TestCase):
    def setUp(self):
        self.s = tempfile.mkdtemp(prefix='ct', dir='/tmp'); self.vms = []
    def tearDown(self):
        for v in self.vms:
            if v.p.poll() is None: v.p.kill(); v.p.wait()
            if v.p.stderr: v.p.stderr.close()
            v.c.close(); v.d.close()
        for i in range(100):                                    # a killed helper's swtpm takes a moment to go
            try: shutil.rmtree(self.s); break
            except OSError:
                if i == 99: raise
                time.sleep(.05)
    def vm(self):
        v = Vm(self.s); self.vms.append(v); return v
    def tree(self, v):
        res, root, _ = v.pw(1, bytes([2, 2])); self.assertEqual(res, 0); return root
    def insert(self, v, **k):
        res, root, body = v.pw(2, leaf_req(**k)); self.assertEqual(res, 0); return body
    def auth(self, v, leaf, le): return v.pw(4, le + leaf + PATH)

    def test_firmware_state(self):
        v = self.vm()
        mode = hashlib.sha1(bytes([1, 0, 1])).digest() + bytes(12)
        self.assertEqual(v.pcr(0), H(bytes(32) + mode)); self.assertEqual(v.pcr(1), H(bytes(32) + b'PCR1' + bytes(28)))
        rc, b = v.cmd(0x169, struct.pack('>I', 0x1001007)); self.assertEqual(rc, 0)            # NV_ReadPublic
        self.assertTrue(struct.unpack('>I', b[8:12])[0] & (1 << 14)); self.assertTrue(struct.unpack('>I', b[8:12])[0] & (1 << 11), 'not write-locked')
        # Platform hierarchy is off: HierarchyChangeAuth(platform) must be refused.
        rc, _ = v.cmd(0x129, struct.pack('>I', 0x4000000c) + struct.pack('>I', 9) + struct.pack('>IHBH', 0x40000009, 0, 0, 0) + bytes(2), tag=0x8002)
        self.assertNotEqual(rc, 0)
    def test_reset_runs_firmware_again(self):
        v = self.vm(); a = v.pcr(0); v.power_on(); self.assertEqual(v.pcr(0), a)
    def test_manufacturer_is_simulator(self):
        # ChromeOS only uses PinWeaver on a TPM made by 'CROS' or 'SIMU'.
        v = self.vm()
        for first, count in (0x105, 1), (0x100, 64):
            rc, b = v.cmd(0x17a, struct.pack('>III', 6, first, count)); self.assertEqual(rc, 0)
            n = struct.unpack('>I', b[5:9])[0]; props = dict(struct.unpack('>II', b[9 + 8 * i:17 + 8 * i]) for i in range(n))
            self.assertEqual(len(b), 9 + 8 * n); self.assertEqual(props[0x105], 0x53494d55)
        self.assertGreater(n, 10); self.assertNotEqual(v.cmd(0x17a)[0], 0)
    def test_locality_command(self):
        self.assertEqual(self.vm().cmd(0x20001000, b'\0'), (0, b''))
    def test_unknown_vendor_command(self):
        self.assertNotEqual(self.vm().cmd(0x20000000, struct.pack('>H', 99))[0], 0)
    def test_right_and_wrong_pin(self):
        v = self.vm(); self.tree(v); leaf = self.insert(v)
        self.assertNotIn(HE, leaf); self.assertNotIn(LE, leaf)
        res, _, b = self.auth(v, leaf, b'x' * 32); self.assertEqual(res, 0x1000b, hex(res)); self.assertNotIn(HE, b)
        leaf = b[68:]; res, _, b = self.auth(v, leaf, LE); self.assertEqual(res, 0, hex(res)); self.assertEqual(b[4:36], HE)
    def test_lockout_survives_restart(self):
        v = self.vm(); self.tree(v); leaf = first = self.insert(v)
        for _ in range(5): res, _, b = self.auth(v, leaf, b'x' * 32); self.assertEqual(res, 0x1000b); leaf = b[68:]
        for again in range(2):
            res, _, b = self.auth(v, leaf, LE); self.assertEqual(res, 0x1000e, hex(res)); self.assertNotIn(HE, b)
            res, _, b = self.auth(v, first, LE); self.assertNotEqual(res, 0, 'old copy of the PIN record accepted')
            v.close(); v = self.vm()
        res, _, b = v.pw(5, RS + b'\1' + leaf + PATH); self.assertEqual(res, 0, hex(res))
        res, _, b = self.auth(v, b, LE); self.assertEqual(res, 0, hex(res)); self.assertEqual(b[4:36], HE)
    def test_kill_keeps_attempts(self):
        v = self.vm(); self.tree(v); leaf = self.insert(v); _, root, b = self.auth(v, leaf, b'x' * 32)
        v.p.send_signal(signal.SIGKILL); v.p.wait(); v = self.vm()
        self.assertEqual(v.pw(6, bytes(32))[1], root); self.assertEqual(self.auth(v, b[68:], LE)[0], 0)
    def test_boot_count(self):
        v = self.vm(); self.tree(v); a = struct.unpack('<I', v.pw(8)[2][:4])[0]
        v.power_on(); self.assertEqual(struct.unpack('<I', v.pw(8)[2][:4])[0], a + 1)
    def test_pcr_bound(self):
        v = self.vm(); self.tree(v); good = b'\3\0' + H(v.pcr(0) + v.pcr(1)) + bytes(34); bad = b'\1\0' + bytes(32) + bytes(34)
        self.assertEqual(self.auth(v, self.insert(v, pcrs=good), LE)[0], 0)
        self.tree(v); self.assertNotEqual(self.auth(v, self.insert(v, pcrs=bad), LE)[0], 0)
    def test_short_vendor_command_and_oversized(self):
        v = self.vm(); v.cmd(0x20000000); v.pw(1, b'\2'); v.pw(4, bytes(2000)); self.assertEqual(len(v.pcr(0)), 32)
    def test_split_writes(self):
        v = self.vm(); m = struct.pack('>HIIH', 0x8001, 16, 0x20000000, 37) + bytes([2, 8, 0, 0])
        for x in m: v.d.sendall(bytes([x])); time.sleep(.002)
        v.rd(v.d, 10); 
    def test_device_keys_differ(self):
        self.vm(); a = slurp(self.s + '/device-key'); self.assertEqual(os.stat(self.s + '/device-key').st_mode & 0o77, 0)
        t = tempfile.mkdtemp(prefix='ct', dir='/tmp'); v = Vm(t); self.vms.append(v); b = slurp(t + '/device-key'); shutil.rmtree(t)
        self.assertEqual(len(a), 32); self.assertNotEqual(a, b)
    # A ChromeOS reset asks the firmware to clear the TPM at the next power-on (vendor command CLEAR).
    def own(self, v, old, new):
        rc, _ = v.cmd(0x129, struct.pack('>I', 0x40000001) + auth(old) + struct.pack('>H', len(new)) + new, tag=0x8002); return rc  # HierarchyChangeAuth(owner)
    def lock_clear(self, v):
        return v.cmd(0x127, struct.pack('>I', 0x4000000a) + auth(b'') + b'\1', tag=0x8002)[0]                                     # ClearControl(lockout, disable)
    def index(self, v):
        return v.cmd(0x169, struct.pack('>I', 0x1800004))[0]
    def define(self, v, pw):
        pub = struct.pack('>IHIHH', 0x1800004, 0xb, 0x00020002, 0, 8)                                                              # OWNERWRITE, OWNERREAD
        return v.cmd(0x12a, struct.pack('>I', 0x40000001) + auth(pw) + bytes(2) + struct.pack('>H', len(pub)) + pub, tag=0x8002)[0]
    def test_clear_waits_for_power_on(self):
        v = self.vm(); self.assertEqual(self.own(v, b'', b'secret'), 0); self.assertEqual(self.define(v, b'secret'), 0); self.assertEqual(self.lock_clear(v), 0)
        self.assertEqual(v.cmd(0x20000000, struct.pack('>H', CLEAR))[0], 0)
        self.assertEqual(self.index(v), 0, 'cleared too early'); v.power_on()
        self.assertNotEqual(self.index(v), 0, 'the old index is still there'); self.assertEqual(self.own(v, b'', b'second'), 0, 'the old owner password is still set')
        v.power_on(); self.assertEqual(self.own(v, b'second', b''), 0, 'cleared twice')
        self.assertEqual(v.cmd(0x169, struct.pack('>I', 0x1001007))[0], 0, "the firmware's index is gone")
    def test_clear_request_survives_quitting(self):
        v = self.vm(); self.assertEqual(self.own(v, b'', b'secret'), 0); self.assertEqual(v.cmd(0x20000000, struct.pack('>H', CLEAR))[0], 0)
        v.close(); v = self.vm(); self.assertEqual(self.own(v, b'', b''), 0)
    def test_no_clear_without_request(self):
        v = self.vm(); self.assertEqual(self.own(v, b'', b'secret'), 0); v.power_on(); v.close(); v = self.vm()
        self.assertNotEqual(self.own(v, b'', b''), 0); self.assertEqual(self.own(v, b'secret', b''), 0)

if __name__ == '__main__': unittest.main()
