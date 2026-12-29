# Tests

| Test | Runs on | Checks |
|---|---|---|
| `virtio-gpu/test_hostmem_map.py` | Mac | The guest really sees host blob memory that QEMU maps for it |
| `virtio-gpu/test_scanout.py` | Mac | Scanout formats, sub-rectangles, scaling and disabling; opens windows and needs Screen Recording permission |
| `app/test_setup.py`, `app/test_guest_update.py` | Mac | Making a disk, and adding drivers to an image or undoing it; with small made-up images. Need `e2fsprogs` |
| `input/test-cocoa-pointer.c` | Mac | When the window lets the mouse go, and which touches are gestures |
| `input/test-cocoa-capture.m` | Mac | The options that keep the Mac from acting on swipes |
| `input/swipe-test.swift` | Mac, with a hand | Whether macOS really ignores three-finger swipes with those options. Asks for six swipes; `--see` checks the test itself |
| `input/fingers.py` | Mac, with a running VM | Moves made-up fingers on the VM's touchpad |
| `../tpm/test-cros-tpm.py` | Mac | The TPM helper; `make -C tpm test` |
| `lavapipe/dmabuf-height.c` | Linux arm64; the host-copy part needs a virtio-gpu guest | Lavapipe accepts unpadded dma-bufs, and its pictures reach the host |
| `kernel/udmabuf-unmap.c` | The guest | A dma-buf stays valid after its memfd is closed. On an unfixed kernel this triggers a kernel BUG report, so use a throwaway VM |
| `venus/vkprobe.c`, `fence-fd.c`, `yuv-import.c`, `thread-exit.c` | The guest | The Venus driver: drawing, fences, video frames, unloading. `vkprobe` needs `vert.h` and `frag.h` as below |
| `venus/kvm-blob.c` | The guest | A KVM guest can use GPU memory; fails on an unpatched 6.6 kernel |
| `video/mac-dec-test.sh` | Mac | The Mac's decoder gives the same pictures as ffmpeg's |
| `video/exo-yv12.c` | The guest, with a desktop | Chrome shows YV12 and NV12 buffers as Android makes them; look for color bars |
| `../guest/mac-video/vda-test.c`, `yv12-test.c` | The guest | The video library, also inside crosvm's sandbox rules; buffers for video frames |
| `nested-memory/` | The guest | Speed of a nested VM with small and large pages. The scripts expect their files in `/tmp` and `/usr/local/nb` |
| `audio/kmsg-stall.sh`, `kmsg-stall.c` | The guest | How long Android's kernel messages hold up its processors |
| `audio/stalls.c` | The guest | Whether the VM's processors or the sound buffer run late |
| `audio/gap.py` | Anywhere | Reads a kernel trace and shows what Android's processors did before a sound gap |

The `virtio-gpu` tests boot a tiny guest program, not ChromeOS. They need Homebrew's `llvm`:

```bash
QEMU_BIN=/path/to/qemu-system-aarch64 GPU_PREFIX=/path/to/prefix python3 tests/virtio-gpu/test_hostmem_map.py
```

The `input` tests need the QEMU source:

```bash
cc -Wall -Wextra -I /path/to/qemu/ui -o pointer tests/input/test-cocoa-pointer.c && ./pointer
cc -Wall -Wextra -I /path/to/qemu/ui -framework AppKit -o capture tests/input/test-cocoa-capture.m && ./capture
swiftc -o swipe-test tests/input/swipe-test.swift && ./swipe-test
```

For the Lavapipe test:

```bash
cd tests/lavapipe
glslangValidator -V --vn vert -o vert.h tri.vert
glslangValidator -V --vn frag -o frag.h tri.frag
gcc -O1 -o dmabuf-height dmabuf-height.c -lvulkan
VK_DRIVER_FILES=/path/to/lavapipe_icd.json ./dmabuf-height
```
