# Tests

| Test | Runs on | Checks |
|---|---|---|
| `virtio-gpu/test_hostmem_map.py` | Mac | The guest really sees host blob memory that QEMU maps for it |
| `virtio-gpu/test_scanout.py` | Mac | Scanout formats, sub-rectangles, scaling and disabling; opens windows and needs Screen Recording permission |
| `lavapipe/dmabuf-height.c` | Linux arm64; the host-copy part needs a virtio-gpu guest | Lavapipe accepts unpadded dma-bufs, and its pictures reach the host |
| `kernel/udmabuf-unmap.c` | The guest | A dma-buf stays valid after its memfd is closed. On an unfixed kernel this triggers a kernel BUG report, so use a throwaway VM |

The Mac tests boot a tiny guest program, not ChromeOS. They need Homebrew's `llvm`:

```bash
QEMU_BIN=/path/to/qemu-system-aarch64 GPU_PREFIX=/path/to/prefix python3 tests/virtio-gpu/test_hostmem_map.py
```

For the Lavapipe test:

```bash
cd tests/lavapipe
glslangValidator -V --vn vert -o vert.h tri.vert
glslangValidator -V --vn frag -o frag.h tri.frag
gcc -O1 -o dmabuf-height dmabuf-height.c -lvulkan
VK_DRIVER_FILES=/path/to/lavapipe_icd.json ./dmabuf-height
```
