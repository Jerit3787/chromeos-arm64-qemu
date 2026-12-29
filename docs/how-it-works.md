# Problems, causes and fixes

The first problems were found with the old kernel 5.15, but their fixes are still needed.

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

## Android had no network

**Cause:** our own SSH startup job ran `dhcpcd` on `eth0`. ChromeOS's network manager then never finished
configuring it, so Android was told there was no network, although the browser was online.

**Fix:** leave DHCP to ChromeOS (`guest/init/zz-sshd.conf`).

## The guest did not see blob memory

**Cause 1:** HVF does not notice when host pages are replaced with `mmap(MAP_FIXED)`, so the guest kept seeing the old
memory. **Fix:** use real `hv_vm_map()` mappings through QEMU subregions.

**Cause 2:** ChromeOS places blobs at 4 KiB offsets, but HVF maps 16 KiB by default. **Fix:**
`-accel hvf,ipa-granule-size=0x1000`, ported from UTM. `start-rauru.sh` adds it.

## Chrome had no WebGL and a broken desktop

- Host contexts were OpenGL ES 2; Chrome needs 3.0. Both QEMU and virglrenderer now ask for 3.0.
- ANGLE on Metal has multisampled renderbuffers but not multisampled textures. virglrenderer now accepts such guest
  resources and stores them with a single sample, so MSAA has no effect.
- ChromeOS blocks GPU rasterization on virgl. `--ignore-gpu-blocklist` turns it on.

## Programs crashed on the M4

Pointer authentication broke R158 binaries under HVF on the M4. `start-rauru.sh` turns it off with `-cpu host,pauth=off`.


## No mouse pointer

ChromeOS takes QEMU's `usb-tablet` for a touchscreen and hides the pointer. The scripts use `usb-mouse`, which is why the
window captures the mouse.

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

## Ads in Android apps stayed black

Video ads played, but the part after them that you can play with was black. These are web pages that draw with WebGL. Four bugs were in the way; the
last one was the cause:

- **Memory that doesn't fit.** MoltenVK offers lazily allocated memory, but not for the pictures ANGLE needs it for, so WebGL with smooth edges failed
  (`tests/venus/lazy-msaa.c`). The Mac's side no longer offers it.
- **Done too early.** Venus lets the GPU write "done" into shared memory. Metal may do that before the work itself is finished. The driver now asks the Mac.
- **A wait that never ended.** The Mac's side sleeps when there is nothing to do, and a lost notification left it asleep. It now also looks by itself.
- **Pictures that are never handed back.** The driver copies a shared picture into the guest's memory when a program releases it. ANGLE acquires a WebGL
  picture once and never releases it, which makes no difference where memory is really shared. Each frame was drawn correctly on the Mac, but nobody else got to see it.
  The driver now copies such pictures after each drawing, until a program releases them for the first time (`tests/venus/shared-keep.c`).

Not covered: shaders that write such a picture as a storage image, and programs that acquire a picture once and then keep reading what others draw into it.

## Android slowed down after a minute

At first all of its memory is in large pages. Then ChromeOS asks for memory back through the balloon, which breaks them up, and no free 2 MB blocks
are left for new ones. Random access to small pages is thousands of times slower here (`tests/nested-memory`).

**Fix:** a fixed size without a balloon, reserved in large pages when Android starts (`guest/android-memory`).

| TikTok's first screen, first start after a boot, one run each | |
|---|---|
| Before (large pages were being repaired by hand during this run) | 84.5 s |
| Fixed size | 28.3 s |
| Fixed size, reserved at the start | 4.5 s |

Reserving wasn't enough. After a fresh setup the Play Store still hadn't opened after five minutes, with 400 MB of Android's memory in small pages:

- **It didn't all fit.** The helper left the last 768 of 4096 MB alone because ChromeOS had little memory left. Android used it anyway, in small pages. Android now gets 3584 MB.
- **Free memory was broken up.** The helper gave up when there were no free 2 MB blocks. It now lets the kernel move memory together first.
- **Reserved memory was taken back.** When ChromeOS ran short after the sign-in, the kernel split large pages that Android hadn't used yet and swapped them out. The helper now locks
  them while Android runs, so other programs are swapped instead.

| `tests/android-memory/reserve-test.c` in ChromeOS | Before | After |
|---|---|---|
| 384 MB, free memory broken up | 64–192 MB in large pages | all |
| 512 MB, then another program uses up the memory | 0 MB still in large pages | all |

Right after a sign-in, Android now starts within 15 s and the Play Store opens in 4.6 s (one run). `tests/android-memory/all-large.sh` checks a running Android.

## Large Linux programs started slowly

An OpenGL program in ChromeOS's Linux environment took more than 6 s to load. The cause was the same as with Android: ChromeOS held most of Linux's memory in
small pages, because Android had already locked most of the large ones. Using a new page took 355 µs, against 6 µs in a large page.

**Fix:** a fixed 2 GB without a balloon (`guest/android-memory/baguette_dev.conf`), reserved by the same helper, and 8 GB instead of 7 for the VM.
ChromeOS gets the 2 GB back when Linux stops. The helper needed four changes:

- **8 GB turned large pages off.** From 7 GB, ChromeOS sets `shmem_enabled` to `advise`, so only memory marked with `MADV_HUGEPAGE` gets large pages. The helper used `fallocate()`, got small pages for
  Android too, and reported success. It now marks the memory, and its log says how much really is in large pages.
- **File cache was in the way.** After some hours most free memory is file cache. The helper drops clean cache, once per VM.
- **Free pages were hidden.** Each processor keeps thousands of free pages for itself, and `compact_memory` doesn't collect them. Asking for large pages does, so the helper asks for some and gives them back.
- **Two VMs at once.** Each VM gets its own process, which sleeps until the VM ends.

| Linux environment, Android running | Before | After |
|---|---|---|
| Using a new page, median (`tests/nested-memory/page-cost.c`) | 355 µs | 1.2 µs |
| First OpenGL picture of a GTK window (`tests/linux/gtk-gl.py`) | more than 6 s | 0.8 s, then 0.1 s |
| Pictures per second in that window | 27 | 58–60 |

A game in Android runs as before with Linux open next to it: 50–53 updates per second, no gap over 50 ms.

With the memory full of cache, the old helper reserved 64 of 256 MB. The new one got everything in 15 of 16 runs
(`tests/android-memory/reserve-two.c`), before the change for 8 GB.

## A program's graphics sometimes didn't start

About 1 in 200 programs got `VK_ERROR_OUT_OF_HOST_MEMORY` at the start, and the Mac's log said `failed to get reply of blob 0`.

**Cause:** virglrenderer's render server makes a socket for each program, sends one end to QEMU and closes its own copy at once. For a moment only the message holds
the socket. macOS can then take it for garbage and disconnect it.

**Fix:** the server keeps its copy until QEMU's next request (`virglrenderer-context-handover.patch`).

| Starts that failed | Before | After |
|---|---|---|
| On the Mac without a VM (`tests/venus/start-many.c`) | 84 of 4043 | 0 of 3727 |
| The same while other sockets are handed over | 859 of 5087 | 0 of 3954 |
| Small Vulkan programs in ChromeOS, three at a time | 12 of 2223 | 0 of 2208 |

## The first Linux app after a restart didn't open

Its icon stayed busy forever. Chrome 158 has two bugs when an app from the launcher, not the Terminal, is the first to start Linux:

- **The wrong add-on.** It loads `termina-dlc`, but Linux needs `termina-tools-dlc` and doesn't start. `guest/linux/zz-linux-addon.conf` loads that one when ChromeOS starts.
- **Too early.** It asks for the app as soon as the VM runs, 5 to 9 s before Linux can open one, gets "Requested container does not exist", and doesn't ask again.
  `guest/linux/linux-launch.c` watches for this answer and sends the same request again when Linux reports that it's ready (`tests/linux/lost-launch.c`).

## Android was slow at mapping memory

**Cause:** Android's kernel maps files 16 pages at a time. For every page it asks the processor whether it marks used pages by itself, by reading
`ID_AA64MMFR1_EL1`. KVM has to answer that, which takes about 0.1 ms in a VM in a VM. While taking two screenshots, 15,839 of 16,252 traps in ChromeOS's `kvm_exit` trace came
from this one instruction.

**Fix:** `guest/android-kernel/patch.py` replaces the two reads with the answer that Android gets here anyway: no. The kernel then does the marking.

| Old and new kernel in turn, on a Mac short of memory | Before | After |
|---|---|---|
| Mapping one page (`tests/android/pte-test.sh`) | 98–123 µs | 0.15–0.9 µs |
| Opening Android's settings from cold | 9.3–13.3 s | 2.4–8.5 s |
| Restarting Android, until its screen appears | 61–64 s | 34–41 s |

Scrolling did not get clearly better.

These were measured when the Mac had compressed most of the VM's memory. In a freshly started VM, Android's settings open in 0.3 s.

## Recordings in Android started slowly

**Cause:** the first time Android's processor reads a graphics buffer, ChromeOS's KVM mapped it one 4 KiB page at a time: 2025 faults for a 1080p picture. An encoder uses about 19
buffers in turn, so a recording was slow until all of them had been used.

**Fix:** after such a fault, KVM also maps up to 63 pages around it (`linux-6.6-kvm-pfnmap-fault-around.patch`). `/sys/module/kvm/parameters/pfnmap_fault_around` changes the
number while ChromeOS runs; 0 turns it off.

| Same kernel, off and on in turn | Off | On |
|---|---|---|
| First touch of a buffer, per page (`tests/kernel/kvm-touch.c`) | 33 µs | 3.7 µs |
| First read of a 1080p picture in Android (`tests/android/buffer-read.c`) | 71–76 ms | 12 ms |
| First 50 pictures of a 1080p recording (`tests/android/gpu-enc.c`) | 26–28 per second | 84–87 per second |
| Its first picture | after 450–598 ms | after 122 ms |

The test for this found another bug: a KVM guest could write to graphics memory in a read-only slot (`linux-6.6-kvm-readonly-pfnmap.patch`).

`screenrecord` can't show how fast recording is. Each app window goes to ChromeOS by itself, so Android's own screen picture is empty and never changes. Use
`tests/android/gpu-enc.c`.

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

Encoding goes the same way, in the other direction. Problems there:

- **The bit rate stayed far too low.** crosvm opens the encoder with a tiny rate and limit, and later only raises the rate. VideoToolbox can't take a limit back, so the encoder now
  replaces it with a very high one.
- **The Mac can take the encoder away**, for example when it sleeps. QEMU then opens another one and encodes the unfinished pictures again.
- Only H.264 is offered. Android's log says it could not create the VP8 and VP9 encoders; that is normal.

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

As root in ChromeOS, `android-sh -c 'logcat -d -v time'` and `getprop` work; `am`, `pm`, `dumpsys` and `setprop` are denied.

For those, use `adb`. Turn on ADB debugging in Android's developer options (Android settings > System), run `adb devices` in ChromeOS and allow the connection in
Android. Whoever has that key controls Android, so turn it off again afterwards.

## Android waited for QEMU

**Cause 1:** a processor of the VM took QEMU's big lock each time it left the VM. The main thread holds that lock while it works on graphics, 25–48% of the time.
With a game running, the processors spent 21–30% of their time waiting for it. Most of the exits, 27,000 a second, are accesses to `CNTHCTL_EL2`: KVM in ChromeOS makes them each time it switches to Android.

**Fix:** these exits, and notifying virtio devices, no longer take the lock (`qemu-11.2.0-hvf-exits-without-bql.patch`).

**Cause 2:** Android's pictures reach ChromeOS through the VM's memory. For each one ANGLE made a new Metal buffer, and filling fresh memory took longer than the copying itself.

**Fix:** virglrenderer copies the picture into a buffer that it keeps, and the GPU does the rest (`virglrenderer-upload-buffer.patch`).

| | Before | After |
|---|---|---|
| Processors waiting for the lock | 21–30% | 1–4% |
| Processor time for a 2560x1600 picture (`tests/virtio-gpu/upload-pieces.sh -speed`) | 6 ms | 2.4 ms |
| QEMU's main thread busy, same game | 44–48% | 21–24% |

The game went from 33–38 to 47–48 pictures a second. Part of that may be the game settling after its start: one short sample just before the second fix also had 49.

### Android's permission popups were invisible

Android draws these popups with the CPU into memory that it shares with ChromeOS. A Chromebook's GPU reads that memory itself. Here the texture is on the
Mac, and nothing told the Mac to update it, so an app only became dark and seemed stuck.

**Fix:** virglrenderer updates such a texture from the guest's memory just before it is read, unless the GPU drew into it or the guest already sent it
(`virglrenderer-refresh-from-guest.patch`). The guest needs no change.

### The Linux Terminal froze the screen

Chrome draws the desktop and all web pages with one OpenGL context. virglrenderer told the guest that a shader may use
32 textures, but ANGLE on Metal allows 16. Opening the Terminal of the Linux environment froze the whole screen: its
drawing used more than 16, the Mac refused the program, and virglrenderer then dropped everything that Chrome drew.
Now the guest gets the Mac's real limit, and only the draws of a refused program are skipped
(`virglrenderer-refused-programs.patch`). The second part is needed anyway: Mesa in ChromeOS always promises 4096
uniform vectors, and the Mac allows 1024.

## IPv6 connections hung

QEMU's network offered the VM IPv6 although the Mac's own connection had none, so an IPv6 connection hung until its timeout instead of failing at once. `start-rauru.sh` turns it off
with `ipv6=off`. Remove that if your network has IPv6 and you need it.

## Diagnostics showed 0.000 GHz

A Chromebook's processor driver reports the speed; the VM had none.

**Fix:** QEMU's `mac-cpu` device (`qemu-11.2.0-cpu-speed.patch`) divides the cycles that QEMU used by the time it was running, both from `proc_pid_rusage`. That is
the speed ChromeOS really got, needs no administrator rights, and is one number for all processors, because macOS moves them between its cores. The highest speed is from
the tables of the Mac's power manager. A small driver (`linux-6.6-mac-cpufreq.patch`) shows them.

- With two busy processors ChromeOS showed 3.79 to 3.87 GHz; counting instructions of one cycle each gave 3.75 to 3.80 GHz.
- ChromeOS wants to choose a governor and logs errors if it can't. So any can be chosen, but none has an effect: macOS decides on the speed.
- ChromeOS's KVM answers when Android's kernel asks for the list of speeds. It used the driver's list without looking if there is one, and crashed as soon as Android started,
  which it does only after the sign-in. The patch corrects that too. Android gets the same answers as without the driver.
- The name is left out on purpose. ChromeOS only knows Qualcomm's, MediaTek's and Rockchip's on ARM: with the name in the place it reads, it showed "Qualcomm Snapdragon Apple M4"
  and told Android that Qualcomm made the chip. Games may choose their graphics settings by that.
