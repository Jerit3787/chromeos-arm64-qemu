# Tests

| Test | Runs on | Checks |
|---|---|---|
| `virtio-gpu/test_hostmem_map.py` | Mac | The guest really sees host blob memory that QEMU maps for it |
| `virtio-gpu/test_scanout.py` | Mac | Scanout formats, sub-rectangles, scaling and disabling; opens windows and needs Screen Recording permission |
| `virtio-gpu/upload-pieces.sh` | Mac | Pictures sent to virglrenderer arrive unchanged, in many formats, sizes and pieces, also when the GPU is still using the previous one; `-speed` measures |
| `virtio-gpu/upload-guest.c` | The guest | The same from inside ChromeOS |
| `virtio-gpu/unsent.c` | Mac | Pictures in shared memory that the guest never sent are shown, and what the GPU drew is kept: `TEST=unsent` before `upload-pieces.sh` |
| `virtio-gpu/unsent-guest.c` | The guest | The same with ChromeOS's own minigbm and OpenGL |
| `virtio-gpu/limits-guest.c` | The guest | Programs may use as many textures as OpenGL says, and one that the Mac refuses doesn't stop other drawing |
| `qemu/notify-lock.py` | Mac | The VM's processors don't wait for QEMU's lock when they notify a device or switch to a VM of their own |
| `app/test_setup.py`, `app/test_guest_update.py` | Mac | Making a disk, and adding drivers to an image or undoing it; with small made-up images. Need `e2fsprogs` |
| `input/test-cocoa-pointer.c` | Mac | When the window lets the mouse go, and which touches are gestures |
| `input/test-cocoa-capture.m` | Mac | The options that keep the Mac from acting on swipes |
| `input/swipe-test.swift` | Mac, with a hand | Whether macOS really ignores three-finger swipes with those options. Asks for six swipes; `--see` checks the test itself |
| `input/fingers.py` | Mac, with a running VM | Moves made-up fingers on the VM's touchpad |
| `../tpm/test-cros-tpm.py` | Mac | The TPM helper; `make -C tpm test` |
| `kernel/udmabuf-unmap.c` | The guest | A dma-buf stays valid after its memfd is closed. On an unfixed kernel this triggers a kernel BUG report, so use a throwaway VM |
| `kernel/cpu-speed.sh` | The guest | The processor's speed reaches ChromeOS, and nothing else changes because of it |
| `kernel/kvm-cpufreq.c`, `kernel/android-kernel.sh` | The guest | Android's kernel can ask for the processor's speed. A bug here crashes ChromeOS as soon as Android starts, so use a throwaway VM |
| `kernel/kvm-touch.c` | The guest | How long a KVM guest takes to touch a graphics buffer for the first time, and that it always gets the right pages; also that read-only memory stays read-only |
| `venus/vkprobe.c`, `fence-fd.c`, `yuv-import.c`, `thread-exit.c` | The guest | The Venus driver: drawing, fences, video frames, unloading. `vkprobe` needs `vert.h` and `frag.h` as below |
| `venus/shared-keep.c` | The guest | A shared picture that is never handed back, as with WebGL in Android, still gets every drawing |
| `venus/lazy-msaa.c`, `webgl-msaa.c` | The guest | Smooth edges as Android's WebGL draws them: the memory for them, and the drawing with Chrome's own ANGLE. `webgl-msaa` cases 3 to 5 pass; 0 to 2 (no samples) still fail |
| `venus/shared-wait.c`, `idle-wait.c` | The guest | Waiting for the GPU always ends, and not before the picture is complete |
| `venus/start-many.c` | Mac | Starting a program's graphics always works, thousands of times |
| `venus/kvm-blob.c` | The guest | A KVM guest can use GPU memory; fails on an unpatched 6.6 kernel |
| `video/mac-dec-test.sh` | Mac | The Mac's decoder gives the same pictures as ffmpeg's |
| `video/mac-enc-test.sh` | Mac | The Mac's encoder: every picture comes out, in order, close to the original, at the asked rate. Needs the QEMU source |
| `video/arc-enc-test.sh`, `arc-enc-init.c` | The guest | Encoding from a small VM with Android's kernel, through crosvm |
| `android/gpu-enc.c`, `gpu-enc-check.py` | Android, then the Mac | Encodes pictures drawn by the GPU, shows how fast, and checks each picture |
| `android/buffer-read.c` | Android | How fast the processor reads graphics buffers, the first time and after that |
| `android/pte-test.sh`, `pte-init.c` | The guest | How long Android's kernel takes to map or copy a page |
| `video/exo-yv12.c` | The guest, with a desktop | Chrome shows YV12 and NV12 buffers as Android makes them; look for color bars |
| `../guest/mac-video/vda-test.c`, `vea-test.c`, `yv12-test.c` | The guest | The video library's decoder and encoder, also inside crosvm's sandbox rules; buffers for video frames |
| `android-memory/reserve-test.c` | The guest | Whether `vm-reserve-memory` gets large pages when free memory is broken up, and whether a VM keeps them when memory runs out |
| `android-memory/reserve-two.c` | The guest | The same with several VMs at once, also with the memory full of file cache: large pages, giving memory back, and the helper's own processor use |
| `android-memory/linux-vm.sh` | The guest | How fast new memory is in a small Linux VM with small pages, a balloon or a fixed size |
| `linux/lost-launch.c` | The guest, not signed in | A Linux app that was clicked too early is opened once when Linux is ready, and nothing is opened twice |
| `linux/gtk-gl.py` | The Linux environment | How long a GTK window takes to show its first OpenGL picture |
| `android-memory/all-large.sh` | The guest, with Android running | Whether all memory that Android uses is in large pages |
| `nested-memory/` | The guest | Speed of a nested VM with small and large pages. The scripts expect their files in `/tmp` and `/usr/local/nb`. `page-cost.c` times new pages |
| `audio/kmsg-stall.sh`, `kmsg-stall.c` | The guest | How long Android's kernel messages hold up its processors |
| `audio/stalls.c` | The guest | Whether the VM's processors or the sound buffer run late |
| `audio/gap.py` | Anywhere | Reads a kernel trace and shows what Android's processors did before a sound gap |

The `virtio-gpu` tests boot a tiny guest program, not ChromeOS. They need Homebrew's `llvm`:

```bash
QEMU_BIN=/path/to/qemu-system-aarch64 GPU_PREFIX=/path/to/prefix python3 tests/virtio-gpu/test_hostmem_map.py
```

The other two on the Mac:

```bash
VIRGL_SRC=/path/to/virglrenderer tests/virtio-gpu/upload-pieces.sh "$PREFIX/include" work/rauru-vm/lib work/rauru-vm/lib/libvirglrenderer.1.dylib
python3 tests/qemu/notify-lock.py work/rauru-vm/bin/qemu-system-aarch64 work/vmlinuz-r158-6.6.G     # needs zig
```

`VIRGL_SRC` is the source with its `build` folder.

```bash
cc -I "$PREFIX/include/virgl" -o start-many tests/venus/start-many.c work/rauru-vm/lib/libvirglrenderer.1.dylib
V=$PWD/work/rauru-vm; DYLD_FRAMEWORK_PATH=$V/Frameworks DYLD_LIBRARY_PATH=$V/lib RENDER_SERVER_EXEC_PATH=$V/libexec/virgl_render_server \
  VK_DRIVER_FILES=$V/moltenvk/icd.json ./start-many 15 1
```

The `input` tests need the QEMU source:

```bash
cc -Wall -Wextra -I /path/to/qemu/ui -o pointer tests/input/test-cocoa-pointer.c && ./pointer
cc -Wall -Wextra -I /path/to/qemu/ui -framework AppKit -o capture tests/input/test-cocoa-capture.m && ./capture
swiftc -o swipe-test tests/input/swipe-test.swift && ./swipe-test
```

For `venus/vkprobe.c`:

```bash
glslangValidator -V --vn vert -o vert.h tests/lavapipe/tri.vert
glslangValidator -V --vn frag -o frag.h tests/lavapipe/tri.frag
```

`lavapipe/dmabuf-height.c` belongs to the old setup, which is no longer supported.
