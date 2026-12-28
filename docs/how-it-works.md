# Problems, causes and fixes

## Android took more than 8 minutes to boot

**Cause:** while Android booted, about 80% of the virtual CPUs' time went on waiting for one lock in Apple's
Hypervisor.framework (`map_nested_space`, `set_pstate`), about 10% on a linear search of the nested mappings, and about 7% on
running the guest. ChromeOS kernels are built without transparent huge pages, so Android's memory is mapped 4 KiB at a time and
every page goes through that path.

**Fix:** build the kernel with `CONFIG_TRANSPARENT_HUGEPAGE=y` and set
`/sys/kernel/mm/transparent_hugepage/shmem_enabled` to `always`.

| Touch 1 GiB in a nested VM, 8 CPUs | First pass | Second pass |
|---|---|---|
| 4 KiB pages | 21.8 s | 16.6 s |
| Large pages | 0.65 s | 0.19 s |

Fewer CPUs don't solve it: with 4 KiB pages, 1 CPU still took 13.7 s and 8.4 s. Android then booted in 26 and 27 seconds.

## "Bad page cache ... still mapped when deleted"

**Cause:** in 5.15, `udmabuf` lets a dma-buf stay mapped after the memfd behind it is gone.

**Fix:** the dma-buf holds the memfd until it is freed. One run of `tests/kernel/udmabuf-unmap.c` triggered the
report before; 65 runs did not after. Upstream's newer approach (PFNMAP mappings) was avoided because KVM on arm64 in 5.15
works out block mappings from `vm_pgoff` for those, which could map the wrong memory.

## Android had no network

**Cause:** our own SSH startup job ran `dhcpcd` on `eth0`. ChromeOS's network manager then never finished
configuring it, so Android was told there was no network, although the browser was online.

**Fix:** leave DHCP to ChromeOS (`guest/init/zz-sshd.conf`).

## Android windows did not appear

**Cause:** Lavapipe rounds an image's height up to a multiple of 4 rows and reports that size. Android's allocator does
not add those rows, so the guest's Venus driver refused the buffer:

```
MESA-VIRTIO: alloc_size(9330688) mem_req->size(9338880)
VulkanSurface: SkSurface::MakeFromAHardwareBuffer failed
```

**Fix:** linear dma-buf images report their real size. The rasterizer does write whole 4x4 blocks, so each dma-buf mapping
gets a 1 MiB private area after it to absorb those writes.

## Android windows were black

**Cause:** the pixels were correct in guest memory, but the Mac's GPU samples its own copy of a virtio-gpu buffer. That copy
only changes on a `VIRTGPU_TRANSFER_TO_HOST`. Lavapipe draws with the CPU and never asked for one. Sending the
transfers by hand once made the Play Store page appear.

**Fix:** after each submit, Lavapipe uploads the virtio-gpu images it wrote, before it signals completion. The whole image is
sent every time. Writes through storage images are not tracked, and only tightly packed, single-plane 2D images are handled.

## The guest did not see blob memory

**Cause 1:** HVF does not notice when host pages are replaced with `mmap(MAP_FIXED)`, so the guest kept seeing the old
memory. **Fix:** use real `hv_vm_map()` mappings through QEMU subregions.

**Cause 2:** ChromeOS places blobs at 4 KiB offsets, but HVF maps 16 KiB by default. **Fix:**
`-accel hvf,ipa-granule-size=0x1000`, ported from UTM. `run-vm-gpu.sh` adds it.

## Chrome had no WebGL and a broken desktop

- Host contexts were OpenGL ES 2; Chrome needs 3.0. Both QEMU and virglrenderer now ask for 3.0.
- ANGLE on Metal has multisampled renderbuffers but not multisampled textures. virglrenderer now accepts such guest
  resources and stores them with a single sample, so MSAA has no effect.
- ChromeOS blocks GPU rasterization on virgl. `--ignore-gpu-blocklist` turns it on.

## Programs crashed on the M4

Pointer authentication broke R158 binaries under HVF on the M4. The launchers turn it off with `-cpu host,pauth=off`.


## No mouse pointer

ChromeOS takes QEMU's `usb-tablet` for a touchscreen and hides the pointer. `run-vm-gpu.sh` uses `usb-mouse`, which is why the
window captures the mouse.

## The clock was a day behind

This kernel finds no hardware clock. The launcher now passes the Mac's time on the kernel command line, and
`guest/init/zz-fixclock.conf` applies it. The script's logic has been tested in the guest, but not yet a full boot with it.

## Debugging Android

There is no `adb`. As root in ChromeOS, `android-sh -c 'logcat -d -v time'` and `getprop` work; `am`, `pm`, `dumpsys` and
`setprop` are denied.
