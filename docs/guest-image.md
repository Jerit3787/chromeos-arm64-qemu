# Preparing a ChromeOS image

You need your own copy of ChromeOS; none is included or linked here, and you are responsible for following its license.
**Never share a disk image you have signed in on. It contains your account.**

The scripts in `image/` record how the test image was made. They expect files in `work/` that you must extract yourself,
and have only been used for this one combination:

- An `arm64-generic` ChromiumOS VM image (R129) for the partition layout, EFI, first kernel and Mesa OpenGL files.
- A ChromeOS R158 root filesystem for an arm64 board (`cherry`).

| Script | Does |
|---|---|
| `image/inject_cherry.py` | Adds kernel modules and the software TPM to the root filesystem |
| `image/ship_r129_libs.py` | Adds the older libraries that the TPM simulator needs |
| `image/inject_gfx.sh` | Replaces the board's Mali OpenGL files with Mesa's virtio-gpu ones |
| `image/make_hybrid.py` | Assembles the disk image |

`debugfs` can't handle paths with spaces. If your checkout has one, set `NO_SPACE_ROOT` to a symlink to it.

Work on a clone, which costs almost no space on APFS: `cp -c images/chromeos.bin images/test.bin`.

## Files to add to the guest

| File | Install as | Why |
|---|---|---|
| `guest/chrome_dev.conf` | `/etc/chrome_dev.conf` | ChromeOS blocks GPU rasterization on virgl; without this the desktop is partly blank |
| `guest/init/zz-shmem-hugepages.conf` | `/etc/init/` | Turns on large pages for Android's memory |
| `guest/init/zz-fixclock.conf` | `/etc/init/` | Sets the clock; this kernel finds no hardware clock |
| `guest/init/zz-sshd.conf` | `/etc/init/` | Optional: SSH for debugging |
| `guest/wrappers/virgl_render_server` | `/usr/libexec/virgl_render_server` | Avoids a sandbox rule that stops Lavapipe from running compiled code |
| `guest/wrappers/arc-prepare-host-generated-dir` | `/usr/sbin/arc-prepare-host-generated-dir` | Multiplies Android's watchdog timeouts by 60 |

Rename the original of each wrapped program to `<name>.real` first. Build the wrappers with
`CGO_ENABLED=0 GOOS=linux GOARCH=arm64 go build main.go`.

The watchdog wrapper dates from before the large-page kernel, when Android's first boot took 44 minutes. It may no longer be
needed.

## Security

This is a weakened system: the root filesystem is unverified, one sandbox rule is bypassed and the kernel is not
Google's. Use an account you don't mind risking.

- If you enable SSH, install your own public key in `/root/.ssh/authorized_keys`. The well-known ChromiumOS test key gives
  root to anyone who can reach the port. The launchers only listen on 127.0.0.1.
- For debugging you can add `--remote-debugging-port=9222` to `chrome_dev.conf`. It gives full control of the
  browser, including signed-in accounts, so remove it afterwards.
