# ChromeOS arm64 with Android on Apple Silicon

Patches, scripts and notes for running ChromeOS (arm64) in QEMU on an Apple M4 Mac, with GPU-accelerated
graphics, nested virtualization, and Android (ARCVM) including the Play Store.

This is an experiment, not a product. It is not affiliated with Google, and **no ChromeOS image is included**.

## What works

Tested on one machine: Apple M4, 16 GB RAM, macOS 27, with ChromeOS R158 for the board `rauru` (MT8196), kernel 6.6 and QEMU 11.2.0. Android draws on
the Mac's GPU. The R160 beta (16905.10.0) also ran with these drivers and this kernel in a short test of a new installation: Android with a game, Linux,
sound and video. R158 is still the version to use; updating an existing installation to R160 is untested.

| | |
|---|---|
| ChromeOS desktop, WebGL, GPU rasterization | Works, through virgl → ANGLE → Metal |
| `/dev/kvm` in the guest | Works (nested HVF, needs QEMU 11.1 or newer and an M3 or later) |
| Android | Ready 20 s after its VM starts (one measurement) |
| Play Store and apps | The Play Store opens and signs in; TikTok plays videos |
| Video decoding on the Mac | H.264, HEVC and VP9, through VideoToolbox; no AV1 or VP8 |
| Video encoding on the Mac | H.264, through VideoToolbox. Tested in Android with a test program, not with an app yet |
| Sound | Works |
| Battery | ChromeOS shows the Mac's battery |
| Processor speed | ChromeOS shows the speed it really runs at; the processor's name is missing |
| Trackpad | Scrolling and swipes with two to five fingers reach ChromeOS; the Mac leaves them alone meanwhile |
| Mouse | Goes in and out of the window by itself |
| Setup | An app downloads ChromeOS from Google, makes the disk and adds the drivers; later it only updates the drivers |
| ChromeOS updates | Blocked on purpose: they would replace the drivers |
| ChromeOS reset ("powerwash") | Works, and also clears the TPM |
| TPM 2.0 and sign-in with a PIN | Works, with `swtpm` and a small helper |
| Network in ChromeOS and Android | Works |

Known limits:

- `virgl_render_server` crashed twice on the Mac with Android drawing on its GPU. The cause isn't known. A patch for MoltenVK
  that should avoid it is included, but has not been tried with Android.
- Android gets several times slower when the Mac runs short of memory. Restarting ChromeOS seems to help.
- A sound gap now and then is still possible; the fix has only been in use briefly.
- Idle suspend has to be off: the VM froze when ChromeOS went to sleep by itself.
- The app's whole way from the download to Android hasn't been done in one go. Its parts have been tested, the download with a small file.
- After a reset, ChromeOS's welcome screen comes up properly; signing in to Google and Android haven't been tried after one.
- Of games, only Clash of Clans has been tried, without a battle. In ChromeOS itself, MSAA is accepted but has no effect.
- The VM takes 8 GB. On a Mac with 16 GB, expect swapping.
- The Linux environment gets a fixed 2 GB and draws OpenGL with the processor. To change its size, edit `/usr/local/vms/etc/baguette_dev.conf` in ChromeOS and restart Linux.

## How it fits together

```
Android app → ANGLE → Venus → crosvm → virgl_render_server → Venus (patched)     inside ChromeOS
                                                                 │
ChromeOS browser and desktop → virgl ───────────────┐            │
                                                    ▼            ▼
QEMU virtio-gpu → virglrenderer ─────────→ ANGLE → Metal ← MoltenVK              on the Mac
                                                    │
                                                    ▼
                                               Cocoa window

Android video ↔ crosvm ↔ libvda.so ↔ mac-videod ↔ virtio-serial ↔ QEMU ↔ VideoToolbox
```

Android runs in its own VM inside ChromeOS, which is why nested virtualization matters.

## The changes

| Change | Where | Why |
|---|---|---|
| QEMU 11.2.0 with UTM's Cocoa/EGL/Metal display, battery, processor speed, video port, hardware ID, touchpad, less waiting for its lock | [fork](https://github.com/Jerit3787/qemu/tree/utm-cocoa-egl-11.2.0), [patches](patches/) | Upstream has nested HVF but no accelerated display on macOS; Android waited for QEMU a quarter of the time |
| virglrenderer: ES 3.0, MSAA fallbacks, video frames and faster uploads for Metal; three Venus fixes | [fork](https://github.com/Jerit3787/virglrenderer/tree/metal-es30-split-yuv), [patches](patches/) | Chrome needs ES 3.0; NV12 and YV12 need a texture per plane; each picture filled new memory |
| Guest kernel 6.6: config and seven patches | [config](kernel/config-6.6-rauru), [patches](patches/) | Large pages; KVM bugs, two of which stopped Android; quick access to graphics buffers; battery charge; processor speed |
| Venus driver for hosts with MoltenVK | [patch](patches/mesa-25.2.8-venus-moltenvk.patch) | Shared pictures and fences, which macOS can't export; ads were black |
| minigbm: video buffers | [guest/minigbm](guest/minigbm) | Android's video frames got no buffer |
| Video decoder and encoder for Android | [guest/mac-video](guest/mac-video) | There is no video hardware in the VM |
| Android's kernel: two instructions | [guest/android-kernel](guest/android-kernel) | Each page it mapped cost a trap of 0.1 ms |
| Android's memory and console | [guest/android-memory](guest/android-memory) | Small pages and a slow text console held Android up |
| TPM with PinWeaver | [tpm](tpm) | ChromeOS offers no PIN without it |
| App, setup and driver updates | [app](app), [tools](tools), [guest/pack.json](guest/pack.json) | Nobody should have to prepare an image by hand |

[docs/how-it-works.md](docs/how-it-works.md) explains the problems, the evidence and the fixes.

## Use it

1. Build QEMU, the graphics libraries, the kernel and the guest programs: [docs/building.md](docs/building.md).
   This is the hard part: there is nothing prebuilt to download.
2. Put the guest programs into a driver pack: [The driver pack](docs/building.md#the-driver-pack).
3. Build the app and open it. It downloads ChromeOS from Google (1.8 GB), makes `images/chromeos.bin` and starts it. Keep it in this folder.

   ```bash
   app/build.sh && open "ChromeOS VM.app"
   ```

Without the app, `python3 tools/setup.py` does the same preparation and `./start-rauru.sh` starts the VM.
[docs/guest-image.md](docs/guest-image.md) says what is changed in ChromeOS.

The mouse goes to ChromeOS when it enters the window, and comes back when you keep pushing against an edge or press Ctrl+Option+G. While ChromeOS
has it, the Mac's Dock hides and Command-Tab and the Mac's own swipes are off. ChromeOS scrolls the other way than a Mac; change that in its
touchpad settings.

`./vmctl.sh ssh chromeos` opens a shell. Shut down from ChromeOS, by quitting the app, or with `shutdown -h now`; `./vmctl.sh stop chromeos` is
like pulling the plug.

| Variable | Default | |
|---|---|---|
| `VM_FILES` | `work/rauru-vm` | Folder with QEMU and its libraries |
| `KERNEL` | `work/vmlinuz-r158-6.6.G` | Guest kernel |
| `VM_MEM`, `VM_SMP` | `8G`, `8` | Android takes 3.5 GB of it and Linux 2 GB, for as long as they run |
| `SSH_PORT` | `9555` | Port on 127.0.0.1 for SSH |
| `TPM` | `1` | `0` starts without a TPM |
| `COCOA_EXTRA` | `,auto-release=on,trackpad=on` | Empty: click to capture the mouse, and no touchpad gestures |
| `DISK_EXTRA` | `,removable=on` | Empty: ChromeOS may update itself, which breaks this setup |

## No longer supported: `cherry` with kernel 5.15

The first version of this project used ChromeOS for the board `cherry`, kernel 5.15 and QEMU 11.1.3, and Android drew with the CPU (Lavapipe). **It's obsolete.
Don't use it for anything new:** it gets no fixes, has a known KVM bug that can give Android the wrong memory, and its accounts can't be moved to the current setup.

These files belong to it and are only kept for reference: `run-vm-gpu.sh`, `run-vm.sh`, `image/`, `kernel/config-5.15.213-thp`, `guest/chrome_dev.conf`, `tests/lavapipe/dmabuf-height.c`, and the
patches listed as obsolete in [patches/README.md](patches/README.md). The instructions for it are in [the last version that had them](https://github.com/Jerit3787/chromeos-arm64-qemu/tree/ba69750).

## Tests

See [tests/README.md](tests/README.md).

## License

Scripts, tests and documentation: [MIT](LICENSE). Each patch follows the license of the project it changes: QEMU and
Linux GPL-2.0, Mesa and virglrenderer MIT, MoltenVK Apache-2.0. The kernel configs are derived from ChromiumOS's.
`tpm/pinweaver` and the `libvda_*.h` headers are ChromiumOS's, under the BSD license next to them.

The QEMU display code comes from [UTM's QEMU fork](https://github.com/utmapp/qemu); credit for it belongs to the UTM
authors. ANGLE, MoltenVK, libepoxy and Vulkan-Loader are also used from UTM's or osy's forks.
