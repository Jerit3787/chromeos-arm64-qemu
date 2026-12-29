# Preparing a ChromeOS image

No copy of ChromeOS is included. It is downloaded from Google; you are responsible for following its license.
**Never share a disk image you have signed in on. It contains your account.**

`tools/setup.py`, or the app, does all of it:

1. It downloads Google's recovery image for `rauru` from Google's server, from the address in `guest/source.json`, and checks that it's the tested one.
2. It makes a disk with Google's system partition and an empty one for accounts. The second system partition is only 2 MB, so an update can't fit.
3. It adds the driver pack (`tools/guest_update.py`). [Building](building.md#the-driver-pack) says how to make one.
4. It makes an SSH key, `testing_rsa`, and allows only that one in. The app uses it to shut ChromeOS down. It opens your VM, so keep it to yourself.

For an existing image, only step 3 is done, and only if the pack has changed. The image from before is kept as `IMAGE.before-update`, and comes back if
anything goes wrong. `tools/guest_update.py IMAGE PACK --list` shows what would change.

## What is changed in ChromeOS

`guest/pack.json` has the full list, with modes and SELinux labels. By hand, keep a copy of every original.

| File | Install as | Why |
|---|---|---|
| `--ignore-gpu-blocklist` | A line in `/etc/chrome_dev.conf` | ChromeOS blocks GPU rasterization on virgl |
| Kernel modules | `/lib/modules/6.6.147-thp` | |
| Mesa's OpenGL files | `/usr/lib64/` | In place of the ones for the board's own GPU |
| `guest/init/zz-shmem-hugepages.conf` | `/etc/init/` | Turns on large pages for Android's memory |
| Venus driver | `/usr/lib64/libvulkan_virtio.so` | Vulkan on the Mac's GPU; it must also be the `library_path` in `/usr/share/vulkan/icd.d/mali_icd.json` |
| patched minigbm | `/usr/lib64/libminigbm.so.1.0.0` and `libgbm.so.1.0.0` | Buffers for video frames |
| `guest/mac-video/libvda.so` | `/usr/lib64/libvda.so` | Android's video decoder and encoder |
| `guest/mac-video/mac-videod`, `mac-videod.conf`, `org.qemu.MacVideo.conf` | `/usr/sbin/`, `/etc/init/`, `/etc/dbus-1/system.d/` | Passes video to the Mac |
| `guest/ucm/*` | `/usr/share/alsa/ucm/` | Sound; the default timing left gaps |
| `guest/android-kernel/patch.py` | changes `/opt/google/vms/android/vmlinux` | Android maps memory faster |
| `guest/android-memory/arcvm_dev.conf` | `/usr/local/vms/etc/arcvm_dev.conf` | 3.5 GB for Android, no balloon, no text console |
| `guest/linux/linux-launch.c`, `zz-linux-launch.conf`, `zz-linux-addon.conf` | `/usr/sbin/linux-launch`, `/etc/init/` | A Linux app can be the first to start Linux |
| `guest/android-memory/baguette_dev.conf` | `/usr/local/vms/etc/baguette_dev.conf` | 2 GB for the Linux environment, no balloon |
| `guest/android-memory/vm-reserve-memory`, `zz-reserve-memory.conf` | `/usr/sbin/`, `/etc/init/` | Reserves the memory of both in large pages and locks it |
| `guest/android-memory/zz-compaction.conf` | `/etc/init/` | Stops the kernel from moving Android's memory around |
| `guest/wrappers/virgl_render_server` | `/usr/libexec/` | Starts the render server without one of its sandbox rules (made for Lavapipe; not tried without that since), and has the Venus driver ask the Mac whether work is done (`VN_PERF`) |
| `guest/wrappers/arc-prepare-host-generated-dir` | `/usr/sbin/` | Multiplies Android's watchdog timeouts by 60, from when its first start took 44 minutes; may no longer be needed |
| `guest/reset/clobber-state` | `/sbin/clobber-state` | Clears the TPM when ChromeOS is reset |
| `guest/reset/zz-vm-defaults.conf` | `/etc/init/` | Puts these memory settings back after a reset |
| `guest/init/zz-sshd.conf` | `/etc/init/` | SSH, for a proper shutdown and debugging |

Rename the original of each wrapped program to `<name>.real` first.

Also remove `vulkan_chrome` from `/etc/ui_use_flags.txt`, and write `1` to `/usr/share/power_manager/disable_idle_suspend`.

A wrong minigbm can leave you with a black screen. Try `guest/mac-video/yv12-test` and `tests/video/exo-yv12` in a copy of the image first.

## Security

This is a weakened system: the root filesystem is unverified, one sandbox rule is bypassed and the kernel is not
Google's. Use an account you don't mind risking.

- SSH only accepts the key that `tools/setup.py` made, and only from this Mac (127.0.0.1). Don't add the well-known ChromiumOS test key: it gives root to
  anyone who can reach the port.
- For debugging you can add `--remote-debugging-port=9222` to `chrome_dev.conf`. It gives full control of the
  browser, including signed-in accounts, so remove it afterwards.
