# ChromeOS arm64 with Android on Apple Silicon

Patches, scripts and notes for running ChromeOS (arm64) in QEMU on an Apple M4 Mac, with GPU-accelerated
graphics, nested virtualization, and Android (ARCVM) including the Play Store.

This is an experiment, not a product. It is not affiliated with Google, and **no ChromeOS image is included**.

## What works

Tested on one machine: Apple M4, 16 GB RAM, macOS 27, ChromeOS R158 with a rebuilt 5.15 kernel.

| | |
|---|---|
| ChromeOS desktop, WebGL, GPU rasterization | Works, through virgl → ANGLE → Metal |
| `/dev/kvm` in the guest | Works (nested HVF, needs QEMU 11.1 and an M3 or later) |
| Android boot | 26 s in the best case; did not finish in 8 minutes before the kernel change |
| Play Store | Opens, signs in and draws its store page |
| Network in ChromeOS and Android | Works |

Known limits:

- Android draws with the CPU (Lavapipe), so expect 3D games to be slow.
- The first Play Store page took about 6 minutes after sign-in, while Android was also installing apps.
- Installing an app by hand, scrolling and games have not been tested.
- MSAA is accepted but has no effect.

## How it fits together

```
Android app → ANGLE → Venus → crosvm → virgl_render_server → Lavapipe (CPU)      inside ChromeOS
                                                                 │ window buffer
ChromeOS browser and desktop → virgl ────────────────────────────┤
                                                                 ▼
QEMU virtio-gpu → virglrenderer → ANGLE → Metal → Cocoa window                   on the Mac
```

Android runs in its own VM inside ChromeOS, which is why nested virtualization matters.

## The changes

| Change | Where | Why |
|---|---|---|
| QEMU 11.1.3 with UTM's Cocoa/EGL/Metal display | [fork](https://github.com/Jerit3787/qemu/tree/utm-cocoa-egl-11.1.3), [patch](patches/qemu-11.1.3-utm-display-port.patch) | Upstream has nested HVF but no accelerated display on macOS |
| virglrenderer: ES 3.0 and MSAA fallbacks for Metal | [fork](https://github.com/Jerit3787/virglrenderer/tree/metal-es30-msaa), [patch](patches/virglrenderer-metal-es30-msaa.patch) | Chrome needs ES 3.0 |
| Guest kernel with large pages | [config](kernel/config-5.15.213-thp) | 4 KiB pages make nested HVF extremely slow |
| Guest kernel: `udmabuf` keeps its memfd | [patch](patches/linux-5.15-udmabuf-keep-memfd.patch) | Fixes `Bad page cache ... still mapped when deleted` |
| Lavapipe: real dma-buf size, upload to the host | [patch](patches/mesa-25.2.8-lavapipe-virtgpu.patch) | Android windows were missing, then black |

[docs/how-it-works.md](docs/how-it-works.md) explains the problems, the evidence and the fixes.

## Use it

1. Build QEMU, the graphics libraries, the kernel and Lavapipe: [docs/building.md](docs/building.md).
2. Prepare your own ChromeOS disk image: [docs/guest-image.md](docs/guest-image.md). This is the hard part, and
   it is not a one-command process.
3. Start it:

   ```bash
   KERNEL=work/vmlinuz-r158-thp2.A ./run-vm-gpu.sh images/chromeos.bin chromeos
   ```

Click the window to capture the mouse; Ctrl+Option+G releases it. `./vmctl.sh ssh chromeos` opens a shell if your
image has sshd set up. Shut down from ChromeOS or with `shutdown -h now`; `./vmctl.sh stop` is like pulling the plug.

| Variable | Default | |
|---|---|---|
| `GPU_PREFIX` | `/private/tmp/gpu-build/prefix` | Where QEMU and its libraries are installed |
| `KERNEL` | `work/vmlinuz-r158-thp2.A` | Guest kernel |
| `VM_MEM`, `VM_SMP` | `6G`, `8` | Android alone takes about 5.4 GB of address space |
| `GPU_XRES`, `GPU_YRES` | `2560`, `1600` | Guest display size |
| `SSH_PORT` | `9555` | Port on 127.0.0.1 for SSH |

## Tests

See [tests/README.md](tests/README.md).

## License

Scripts, tests and documentation: [MIT](LICENSE). Each patch follows the license of the project it changes: QEMU and
Linux GPL-2.0, Mesa and virglrenderer MIT. The kernel config is derived from ChromiumOS's.

The QEMU display code comes from [UTM's QEMU fork](https://github.com/utmapp/qemu); credit for it belongs to the UTM
authors. ANGLE, MoltenVK, libepoxy and Vulkan-Loader are also used from UTM's or osy's forks.
