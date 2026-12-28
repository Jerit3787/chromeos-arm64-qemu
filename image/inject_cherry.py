#!/usr/bin/env python3
"""Inject R129 matching kernel modules + tpm2-simulator stack into the cherry ChromeOS rootfs.

Spike tool: modifies work/cherry-root.img in place via debugfs (ext4), preserving
SELinux labels/modes/ownership copied from the R129 rootfs where applicable.
"""
import os
import stat
import subprocess
import sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# debugfs cannot parse paths with spaces; set NO_SPACE_ROOT to a symlink to the repo if its path has spaces
NO_SPACE_ROOT = os.environ.get("NO_SPACE_ROOT", HERE)
DEBUGFS = "/opt/homebrew/opt/e2fsprogs/sbin/debugfs"
ROOT_IMG = os.path.join(HERE, "work/cherry-root.img")
INJ = os.path.join(HERE, "work/inject")
LABELS = os.path.join(INJ, "labels")
CMDS = os.path.join(HERE, "work/inject/debugfs.cmds")
MOD_SRC_PARENT = os.path.join(HERE, "work/r129-modules")
MOD_NAME = "5.15.164-23200-gf422e3702a62"
MOD_SRC = os.path.join(MOD_SRC_PARENT, MOD_NAME)
MOD_DST = "/lib/modules/" + MOD_NAME

os.makedirs(LABELS, exist_ok=True)


def label_file(name, label):
    p = os.path.join(LABELS, name + ".bin")
    with open(p, "wb") as f:
        f.write(label.encode() + b"\0")
    return p


LBL_SIM_EXEC = label_file("cros_tpm2_simulator_exec", "u:object_r:cros_tpm2_simulator_exec:s0")
LBL_UNCONFINED = label_file("cros_unconfined_exec", "u:object_r:cros_unconfined_exec:s0")
LBL_CONF = label_file("cros_conf_file", "u:object_r:cros_conf_file:s0")
LBL_MOD_FILE = label_file("cros_kernel_modules_file", "u:object_r:cros_kernel_modules_file:s0")
LBL_MOD_KO = label_file("cros_kernel_modules_ko_file", "u:object_r:cros_kernel_modules_ko_file:s0")
LBL_PASSWD = label_file("cros_passwd_file", "u:object_r:cros_passwd_file:s0")

cmds = []


def q(path):
    # debugfs command paths: quote if spaces (none expected inside guest paths)
    return path


def rel(p):
    return os.path.relpath(p, HERE)


def set_meta(path, mode, label):
    cmds.append(f"sif {q(path)} mode 0{mode:o}")
    cmds.append(f"sif {q(path)} uid 0")
    cmds.append(f"sif {q(path)} gid 0")
    cmds.append(f"ea_set -f {rel(label)} {q(path)} security.selinux")


def add_file(local, remote, mode, label, replace=True):
    if replace:
        cmds.append(f"rm {q(remote)}")
    cmds.append(f"write {rel(local)} {q(remote)}")
    set_meta(remote, mode, label)


def main():
    # 1. kernel modules
    cmds.append(f"mkdir {q(MOD_DST)}")
    set_meta(MOD_DST, stat.S_IFDIR | 0o755, LBL_MOD_FILE)
    for dirpath, dirnames, filenames in os.walk(MOD_SRC):
        rel_dir = os.path.relpath(dirpath, MOD_SRC)
        remote_dir = MOD_DST if rel_dir == "." else f"{MOD_DST}/{rel_dir}"
        if remote_dir != MOD_DST:
            cmds.append(f"mkdir {q(remote_dir)}")
            set_meta(remote_dir, stat.S_IFDIR | 0o755, LBL_MOD_FILE)
        for fn in filenames:
            lp = os.path.join(dirpath, fn)
            rp = f"{remote_dir}/{fn}"
            st = os.stat(lp)
            lbl = LBL_MOD_KO if (fn.endswith(".ko") or fn.endswith(".ko.gz") or ".ko." in fn) else LBL_MOD_FILE
            add_file(lp, rp, stat.S_IFREG | stat.S_IMODE(st.st_mode), lbl)

    # 2. tpm2-simulator binaries + init conf
    add_file(os.path.join(INJ, "tpm2-simulator"), "/usr/bin/tpm2-simulator", stat.S_IFREG | 0o755, LBL_SIM_EXEC)
    add_file(os.path.join(INJ, "tpm2-simulator-init"), "/usr/bin/tpm2-simulator-init", stat.S_IFREG | 0o755, LBL_UNCONFINED)
    add_file(os.path.join(INJ, "tpm2-simulator-stop"), "/usr/bin/tpm2-simulator-stop", stat.S_IFREG | 0o755, LBL_UNCONFINED)
    add_file(os.path.join(INJ, "tpm2-simulator.conf"), "/etc/init/tpm2-simulator.conf", stat.S_IFREG | 0o644, LBL_CONF)

    # 3. passwd / group with tpm2-simulator user (uid/gid 20169)
    with open(os.path.join(INJ, "passwd.cherry"), "r") as f:
        passwd = f.read()
    if not passwd.endswith("\n"):
        passwd += "\n"
    if "tpm2-simulator:" not in passwd:
        passwd += "tpm2-simulator:!:20169:20169:Chromium OS tpm2-simulator daemon runs as this user:/dev/null:/bin/false\n"
    with open(os.path.join(INJ, "passwd.new"), "w") as f:
        f.write(passwd)

    with open(os.path.join(INJ, "group.cherry"), "r") as f:
        group = f.read()
    if not group.endswith("\n"):
        group += "\n"
    if "tpm2-simulator:" not in group:
        group += "tpm2-simulator:!:20169:tpm2-simulator\n"
    with open(os.path.join(INJ, "group.new"), "w") as f:
        f.write(group)

    add_file(os.path.join(INJ, "passwd.new"), "/etc/passwd", stat.S_IFREG | 0o644, LBL_PASSWD, replace=True)
    add_file(os.path.join(INJ, "group.new"), "/etc/group", stat.S_IFREG | 0o644, LBL_PASSWD, replace=True)

    with open(CMDS, "w") as f:
        f.write("\n".join(cmds) + "\n")
    print(f"debugfs commands: {len(cmds)}")

    # Run debugfs in a single batch from the no-space symlink dir
    res = subprocess.run([DEBUGFS, "-w", "-f", rel(CMDS), rel(ROOT_IMG)],
                         cwd=NO_SPACE_ROOT, capture_output=True, text=True)
    errs = [l for l in (res.stdout + res.stderr).splitlines() if l.strip() and not l.startswith("debugfs ")]
    print("debugfs rc:", res.returncode, "output lines:", len(errs))
    bad = [l for l in errs if any(k in l for k in ("File exists", "No such file", "error", "Error", "not found", "Is a directory"))]
    print("suspicious lines:", len(bad))
    for l in bad[:15]:
        print("  ", l)
    if res.returncode != 0:
        sys.exit(res.returncode)


if __name__ == "__main__":
    main()
