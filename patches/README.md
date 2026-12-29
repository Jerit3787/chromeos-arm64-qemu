# Patches

| File | Applies to |
|---|---|
| `qemu-11.2.0-utm-display-port.patch` | QEMU 11.2.0 |
| `qemu-11.2.0-chromeos-hwid.patch` | the same, after the display patch |
| `qemu-11.2.0-battery-video.patch` | the same, after the hardware ID patch |
| `qemu-11.2.0-touchpad-auto-release.patch` | the same, after the battery and video patch |
| `qemu-11.2.0-video-encoder.patch` | the same, after the touchpad patch |
| `qemu-11.2.0-hvf-exits-without-bql.patch` | the same, after the video encoder patch |
| `qemu-11.2.0-cpu-speed.patch` | the same, after `qemu-11.2.0-hvf-exits-without-bql.patch` |
| `virglrenderer-split-yuv.patch` | utmapp/virglrenderer `macos-next` at `dd0652b`; includes `virglrenderer-metal-es30-msaa.patch` |
| `virglrenderer-upload-buffer.patch` | the same, after `virglrenderer-split-yuv.patch` |
| `virglrenderer-refresh-from-guest.patch` | the same, after `virglrenderer-upload-buffer.patch` |
| `virglrenderer-refused-programs.patch` | the same, after `virglrenderer-refresh-from-guest.patch` |
| `virglrenderer-lazy-memory.patch` | the same, after `virglrenderer-refused-programs.patch` |
| `virglrenderer-ring-notify.patch` | the same, after `virglrenderer-lazy-memory.patch` |
| `virglrenderer-context-handover.patch` | the same, after `virglrenderer-ring-notify.patch` |
| `linux-6.6-kvm-huge-pfnmap.patch`, `linux-6.6-kvm-scattered-pfnmap.patch`, `linux-6.6-kvm-pfnmap-fault-around.patch`, `linux-6.6-kvm-readonly-pfnmap.patch`, `linux-6.6-udmabuf-keep-memfd.patch`, `linux-6.6-goldfish-battery-charge-now.patch`, `linux-6.6-mac-cpufreq.patch` | ChromiumOS kernel 6.6, `release-R158-16868.B-chromeos-6.6` at `a904fa39a73f` |
| `mesa-25.2.8-venus-moltenvk.patch` | Mesa 25.2.8 |
| `moltenvk-b5680e3-missing-descriptor-set.patch` | utmapp/MoltenVK at `b5680e3`; optional, not tried with Android |

Apply with `patch -p1`. The QEMU and virglrenderer patches are also branches on GitHub, linked from the main README.
None of them has been submitted upstream.

## Obsolete

For the old `cherry` setup with kernel 5.15, which is [no longer supported](../README.md#no-longer-supported-cherry-with-kernel-515).

| File | Applies to |
|---|---|
| `qemu-11.1.3-utm-display-port.patch` | QEMU 11.1.3 |
| `virglrenderer-metal-es30-msaa.patch` | utmapp/virglrenderer `macos-next` at `dd0652b`; now part of `virglrenderer-split-yuv.patch` |
| `linux-5.15-udmabuf-keep-memfd.patch` | ChromiumOS kernel 5.15 (`d8271724728f`, 5.15.213) |
| `mesa-25.2.8-lavapipe-virtgpu.patch` | Ubuntu 24.04's Mesa 25.2.8-0ubuntu0.24.04.5 |

5.15 has the bug that `linux-6.6-kvm-scattered-pfnmap.patch` fixes too, for GEM shmem buffers; there is no patch for it here.
