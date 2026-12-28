#!/usr/bin/env python3
"""Dump the R129 shared-library closure needed by tpm2-simulator and inject it into the cherry rootfs.

R129's tpm2-simulator links against older libbase-core/libbrillo-core symbols that cherry's newer
libraries dropped, so we ship R129's copies in /usr/lib64/tpm2sim and point LD_LIBRARY_PATH at it.
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NO_SPACE = os.environ.get("NO_SPACE_ROOT", HERE)  # a symlink to the repo if its path has spaces
DEBUGFS = "/opt/homebrew/opt/e2fsprogs/sbin/debugfs"
R129_ROOT = os.path.join(HERE, "work/r129-root.img")
CHERRY_ROOT = os.path.join(HERE, "work/cherry-root.img")
LIBS_DIR = os.path.join(HERE, "work/inject/r129libs")
LBL_UNCONFINED = os.path.join(HERE, "work/inject/labels/cros_unconfined_exec.bin")
GUEST_DIR = "/usr/lib64/tpm2sim"

# core runtime libs that come from the (newer, ABI-compatible) cherry rootfs
SKIP = {
    "libc.so.6", "ld-linux-aarch64.so.1", "libm.so.6", "libdl.so.2", "libpthread.so.0",
    "librt.so.1", "libresolv.so.2", "libc++.so.1", "libc++abi.so.1", "libcrypto.so.3",
    "libssl.so.3", "libselinux.so.1", "libgcc_s.so.1",
}


def rel(p):
    return os.path.relpath(p, HERE)


def debugfs(img, cmd, cwd=None):
    r = subprocess.run([DEBUGFS, "-R", cmd, img], cwd=cwd or NO_SPACE,
                       capture_output=True, text=True)
    return r.stdout + r.stderr


def resolve_in_r129(name):
    """Return the guest path of name in R129 rootfs (following symlinks), or None."""
    for d in ("/usr/lib64", "/lib64"):
        p = f"{d}/{name}"
        out = debugfs(R129_ROOT, f"stat {p}")
        if "Type: " not in out or "not found" in out:
            continue
        if "Type: symlink" in out:
            # fast link dest: Fast link dest: "target"
            import re
            m = re.search(r'Fast link dest: "([^"]+)"', out)
            if not m:
                continue
            dest = m.group(1)
            if not dest.startswith("/"):
                dest = os.path.normpath(os.path.join(d, dest))
            out2 = debugfs(R129_ROOT, f"stat {dest}")
            if "Type: " in out2 and "not found" not in out2:
                return dest
            continue
        return p
    return None


def dump_guest_file(guest_path, local_path):
    out = debugfs(R129_ROOT, f"dump {guest_path} {rel(local_path)}")
    return os.path.exists(local_path) and os.path.getsize(local_path) > 0


def main():
    sys.path.insert(0, os.path.join(HERE, "work/venv/lib"))
    from elftools.elf.elffile import ELFFile

    def needed_of(path):
        try:
            with open(path, "rb") as f:
                ef = ELFFile(f)
                dyn = ef.get_section_by_name(".dynamic")
                if dyn is None:
                    return []
                return [t.needed for t in dyn.iter_tags() if t.entry.d_tag == "DT_NEEDED"]
        except Exception as e:
            print("  parse fail", path, e)
            return []

    os.makedirs(LIBS_DIR, exist_ok=True)
    queue = []
    for f in ("tpm2-simulator", "tpm2-simulator-init", "tpm2-simulator-stop"):
        queue += needed_of(os.path.join(HERE, "work/inject", f))
    seen, libs = set(SKIP), {}
    while queue:
        name = queue.pop(0)
        if name in seen:
            continue
        seen.add(name)
        gp = resolve_in_r129(name)
        if not gp:
            print("  R129 lacks", name, "(hoping cherry has it)")
            continue
        lp = os.path.join(LIBS_DIR, name)
        if not dump_guest_file(gp, lp):
            print("  failed to dump", gp)
            continue
        libs[name] = gp
        print(f"  shipped {name:32s} <- {gp} ({os.path.getsize(lp)} bytes)")
        queue += needed_of(lp)

    with open(os.path.join(LIBS_DIR, "closure.txt"), "w") as f:
        for k in sorted(libs):
            f.write(k + "\n")
    print("total shipped libs:", len(libs))

    # Build debugfs commands for cherry rootfs
    cmds = []
    cmds.append(f"rmdir {GUEST_DIR}")  # ignore if missing
    cmds.append(f"mkdir {GUEST_DIR}")
    cmds.append(f"sif {GUEST_DIR} mode 040755")
    cmds.append(f"sif {GUEST_DIR} uid 0")
    cmds.append(f"sif {GUEST_DIR} gid 0")
    cmds.append(f"ea_set -f {rel(LBL_UNCONFINED)} {GUEST_DIR} security.selinux")
    for name in libs:
        lp = rel(os.path.join(LIBS_DIR, name))
        rp = f"{GUEST_DIR}/{name}"
        cmds.append(f"write {lp} {rp}")
        cmds.append(f"sif {rp} mode 0100755")
        cmds.append(f"sif {rp} uid 0")
        cmds.append(f"sif {rp} gid 0")
        cmds.append(f"ea_set -f {rel(LBL_UNCONFINED)} {rp} security.selinux")

    # Update tpm2-simulator.conf: add LD_LIBRARY_PATH env
    orig = open(os.path.join(HERE, "work/inject/tpm2-simulator.conf")).read()
    if "LD_LIBRARY_PATH" not in orig:
        orig = orig.replace("env DEV_VTPMX=/dev/vtpmx\n",
                            f"env DEV_VTPMX=/dev/vtpmx\nenv LD_LIBRARY_PATH={GUEST_DIR}\n")
    newconf = os.path.join(HERE, "work/inject/tpm2-simulator-ldpath.conf")
    open(newconf, "w").write(orig)
    cmds.append("rm /etc/init/tpm2-simulator.conf")
    cmds.append(f"write {rel(newconf)} /etc/init/tpm2-simulator.conf")
    cmds.append("sif /etc/init/tpm2-simulator.conf mode 0100644")
    cmds.append("sif /etc/init/tpm2-simulator.conf uid 0")
    cmds.append("sif /etc/init/tpm2-simulator.conf gid 0")
    cmds.append(f"ea_set -f work/inject/labels/cros_conf_file.bin /etc/init/tpm2-simulator.conf security.selinux")

    cmdfile = os.path.join(HERE, "work/inject/inject_libs.cmds")
    open(cmdfile, "w").write("\n".join(cmds) + "\n")
    r = subprocess.run([DEBUGFS, "-w", "-f", rel(cmdfile), rel(CHERRY_ROOT)],
                       cwd=NO_SPACE, capture_output=True, text=True)
    print("debugfs rc", r.returncode)
    bad = [l for l in (r.stdout + r.stderr).splitlines()
           if l.strip() and ("File not found" not in l and "debugfs " not in l) and any(k in l.lower() for k in ("error", "not a directory", "exists"))]
    for l in bad[:10]:
        print("  ", l)


if __name__ == "__main__":
    main()
