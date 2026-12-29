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

ChromeOS takes QEMU's `usb-tablet` for a touchscreen and hides the pointer. The scripts use `usb-mouse`, which is why the
window captures the mouse.

## The clock was a day behind

Kernel 5.15 finds no hardware clock. The launcher now passes the Mac's time on the kernel command line, and
`guest/init/zz-fixclock.conf` applies it. Kernel 6.6 has a driver for QEMU's clock and doesn't need this.

# The newer setup: kernel 6.6 and the Mac's GPU

## Android stopped 25 seconds after each start

crosvm reported `vcpu hit unknown error: Bad address`. ChromeOS's 6.6 KVM had two bugs with memory that has no normal pages behind it, such as GPU
buffers. Both are reproduced by `tests/venus/kvm-blob.c`:

- It refused every page of a large page except the first (`linux-6.6-kvm-huge-pfnmap.patch`).
- It mapped a scattered buffer as one contiguous block, so the guest used memory that wasn't its own (`linux-6.6-kvm-scattered-pfnmap.patch`).

## Android could not use the Mac's GPU

Mesa's Venus driver reaches the Mac's GPU through MoltenVK, but macOS has no dma-bufs and MoltenVK can't export fences, so importing window buffers
failed and Android found no way to show a picture. The patched driver gives each shared picture a private copy on the Mac and copies
it when the picture changes hands. Fences are exported by the guest's kernel instead. 200 blended layers took 3 ms, against 989 ms with Lavapipe.

Two bugs in this patch were found later. A picture that was handed back undrawn came out magenta. And the driver was unloaded before its
threads had ended, which crashed the render server (`tests/venus/thread-exit.c`).

## Android slowed down after a minute

At first all of its memory is in large pages. Then ChromeOS asks for memory back through the balloon, which breaks them up, and no free 2 MB blocks
are left for new ones. Random access to small pages is thousands of times slower here (`tests/nested-memory`).

**Fix:** a fixed size without a balloon, reserved in large pages when Android starts (`guest/android-memory`).

| TikTok's first screen, first start after a boot, one run each | |
|---|---|
| Before (large pages were being repaired by hand during this run) | 84.5 s |
| Fixed size | 28.3 s |
| Fixed size, reserved at the start | 4.5 s |

## Videos in Android

There is no video hardware in the VM. ChromeOS's crosvm calls a library, `libvda.so`, for it. Ours sends the stream to a service, which passes it through
a virtio-serial port to QEMU, and that uses VideoToolbox. Problems on the way:

- **Closing a video restarted Android.** The library made a system call that crosvm's sandbox forbids. `vda-test -sandbox` checks for that.
- **No pictures.** Android offers four 640x480 buffers before it knows the video's size, and crosvm passes them on late. The service now waits for
  buffers of the right size (`vda-test -stale`).
- **No buffers.** Android asks for NV12 buffers that can go to the display directly, which virtio-gpu doesn't have. minigbm refused them; the patched
  one ignores that wish.
- **Apps with their own decoder stayed blank.** They use YV12, which minigbm refused on virtio-gpu. The first repair handed out the buffers but
  Chrome could not show them, and the whole screen went black. So test with Chrome (`tests/video/exo-yv12.c`), not only by making buffers.

## Gaps in Android's sound

**Cause:** Android's kernel printed its messages on a text console. crosvm adds one by itself, on an emulated serial port whose output ChromeOS throws
away. Every letter leaves the nested VM twice, so one message held a processor up for about 45 ms. Android has 60 ms of
sound in reserve, and starting an app prints several messages about denied permissions. Of four gaps recorded with `tests/audio/gap.py`, three came right
after such a burst; the fourth is not explained.

**Fix:** two lines in `guest/android-memory/arcvm_dev.conf`. It has to be `console=ttynull`; after `console=null` this kernel still takes the port
from the device tree.

| Six messages in a row (`tests/audio/kmsg-stall.sh`, two runs) | With console | Without |
|---|---|---|
| Time to print them | 209–386 ms | 0 ms |
| Real-time threads held up at most | 36–132 ms | 1–8 ms |

Android was ready 20 s after its start, against 44 s the time before (one start each).

## TPM and PIN

QEMU's `swtpm` support gives ChromeOS a TPM, but ChromeOS only offers a PIN if the chip has PinWeaver, Google's check that limits wrong guesses.
`tpm/cros-tpm` sits between QEMU and swtpm, answers those commands with Google's own PinWeaver source, and sets the TPM up as a Chromebook's firmware would.
It protects nothing from someone who can read the Mac's files.

On a disk made for another board, ChromeOS said it couldn't verify the PIN, and then offered to reset itself over and over. `rauru` encrypts home folders in a
way (`IV_INO_LBLK_64`) that needs ext4's `stable_inodes` feature, which that disk didn't have. `tools/setup.py` turns it on.

## A reset left ChromeOS unusable

The welcome screen came back, but the TPM still belonged to the old installation, whose password the reset had erased. A Chromebook's firmware clears
the TPM when ChromeOS asks for it (`crossystem clear_tpm_owner_request`). There is no such firmware here, so `guest/reset/clobber-state` runs before ChromeOS's own
one and sends a private command to `tpm/cros-tpm`, which clears the TPM at the next start.

## Keeping ChromeOS from updating itself

An update would replace the system partition, and the drivers with it. The disk is marked as removable (`removable=on`), and ChromeOS never
updates itself when it runs from one: "Updates permanently disabled". Its add-ons, Android among them, still install.

## Trackpad and mouse

One finger moves the Mac's pointer, and QEMU passes it on as a mouse. Two or more fingers go to a new device, `virtio-touchpad`, and ChromeOS makes scrolling,
pinches and swipes out of them itself.

The mouse is caught when it enters the window (`auto-release=on`). QEMU can't see the end of the guest's screen directly, but the guest reports where its
cursor is: if it stays at an edge while you keep pushing, the mouse goes back to the Mac.

**Three-finger swipes also opened Mission Control.** macOS sends them to the Dock apart from the touches a window gets. Holding them back with an event tap
needs a permission that gives the app control of the whole Mac on macOS 27.3. Turning process switching off while ChromeOS has the mouse
(`NSApplication.presentationOptions`) also stops them and needs none. Apple doesn't document that. It was tried with real swipes up
(`tests/input/swipe-test.swift`). Sideways swipes haven't been checked on a Mac with several desktops.

## Debugging Android

There is no `adb`. As root in ChromeOS, `android-sh -c 'logcat -d -v time'` and `getprop` work; `am`, `pm`, `dumpsys` and
`setprop` are denied.
