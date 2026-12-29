# Preparing a ChromeOS image

No copy of ChromeOS is included. The newer setup downloads it from Google; you are responsible for following its license.
**Never share a disk image you have signed in on. It contains your account.**

## The newer setup

`tools/setup.py`, or the app, does all of it:

1. It downloads Google's recovery image for `rauru` from Google's server, from the address in `guest/source.json`, and checks that it's the tested one.
2. It makes a disk with Google's system partition and an empty one for accounts. The second system partition is only 2 MB, so an update can't fit.
3. It adds the driver pack (`tools/guest_update.py`). [Building](building.md#the-driver-pack) says how to make one.
4. It makes an SSH key, `testing_rsa`, and allows only that one in. The app uses it to shut ChromeOS down. It opens your VM, so keep it to yourself.

For an existing image, only step 3 is done, and only if the pack has changed. The image from before is kept as `IMAGE.before-update`, and comes back if
anything goes wrong. `tools/guest_update.py IMAGE PACK --list` shows what would change.

Accounts made with the older image can't be opened with this one.

### What is changed in ChromeOS

`guest/pack.json` has the full list, with modes and SELinux labels. By hand, keep a copy of every original.

| File | Install as | Why |
|---|---|---|
| `--ignore-gpu-blocklist` | A line in `/etc/chrome_dev.conf` | ChromeOS blocks GPU rasterization on virgl |
| Kernel modules | `/lib/modules/6.6.147-thp` | |
| Mesa's OpenGL files | `/usr/lib64/` | In place of the ones for the board's own GPU |
| `guest/init/zz-shmem-hugepages.conf` | `/etc/init/` | Turns on large pages for Android's memory |
| Venus driver | `/usr/lib64/libvulkan_virtio.so` | Vulkan on the Mac's GPU; it must also be the `library_path` in `/usr/share/vulkan/icd.d/mali_icd.json` |
| patched minigbm | `/usr/lib64/libminigbm.so.1.0.0` and `libgbm.so.1.0.0` | Buffers for video frames |
| `guest/mac-video/libvda.so` | `/usr/lib64/libvda.so` | Android's video decoder |
| `guest/mac-video/mac-videod`, `mac-videod.conf`, `org.qemu.MacVideo.conf` | `/usr/sbin/`, `/etc/init/`, `/etc/dbus-1/system.d/` | Passes video to the Mac |
| `guest/ucm/*` | `/usr/share/alsa/ucm/` | Sound; the default timing left gaps |
| `guest/android-memory/arcvm_dev.conf` | `/usr/local/vms/etc/arcvm_dev.conf` | 4 GB for Android, no balloon, no text console |
| `guest/android-memory/vm-reserve-memory`, `zz-reserve-memory.conf` | `/usr/sbin/`, `/etc/init/` | Reserves that memory in large pages |
| `guest/android-memory/zz-compaction.conf` | `/etc/init/` | Stops the kernel from moving Android's memory around |
| `guest/wrappers/*` | see below | As for the older setup |
| `guest/reset/clobber-state` | `/sbin/clobber-state` | Clears the TPM when ChromeOS is reset |
| `guest/reset/zz-vm-defaults.conf` | `/etc/init/` | Puts Android's memory settings back after a reset |
| `guest/init/zz-sshd.conf` | `/etc/init/` | SSH, for a proper shutdown and debugging |

Also remove `vulkan_chrome` from `/etc/ui_use_flags.txt`, and write `1` to `/usr/share/power_manager/disable_idle_suspend`.

A wrong minigbm can leave you with a black screen. Try `guest/mac-video/yv12-test` and `tests/video/exo-yv12` in a copy of the image first.

## The older setup

The scripts in `image/` record how its image was made. They expect files in `work/` that you must extract yourself,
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

## Files for the older setup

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

- With the older image, if you enable SSH, install your own public key in `/root/.ssh/authorized_keys`. The well-known ChromiumOS test key gives
  root to anyone who can reach the port. The launchers only listen on 127.0.0.1.
- For debugging you can add `--remote-debugging-port=9222` to `chrome_dev.conf`. It gives full control of the
  browser, including signed-in accounts, so remove it afterwards.
