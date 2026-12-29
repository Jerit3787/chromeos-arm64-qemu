# Building

These are the settings used for the tested build, taken from its build files. The whole sequence has not been
repeated from scratch on a clean machine.

## Host libraries

| Component | Source | Commit |
|---|---|---|
| virglrenderer 1.3 | [Jerit3787/virglrenderer](https://github.com/Jerit3787/virglrenderer/tree/metal-es30-split-yuv), branch `metal-es30-split-yuv` | based on `dd0652b` |
| ANGLE (Metal) | [utmapp/WebKit](https://github.com/utmapp/WebKit), `Source/ThirdParty/ANGLE` | `ed78ab6e1a` |
| MoltenVK | [utmapp/MoltenVK](https://github.com/utmapp/MoltenVK) | `b5680e3` |
| libepoxy | [utmapp/libepoxy](https://github.com/utmapp/libepoxy) | `bf98587` |
| Vulkan-Loader | [KhronosGroup/Vulkan-Loader](https://github.com/KhronosGroup/Vulkan-Loader) | `vulkan-sdk-1.4.370.0` |

Install everything in one prefix first; `$PREFIX` below. Don't strip the Vulkan loader with Homebrew binutils' `strip`: it breaks
the file.

virglrenderer:

```bash
meson setup build --prefix="$PREFIX" --buildtype=release -Dvenus=true -Dneptune=true \
  -Drender-server-mode=process -Dvulkan-dload=false -Dtests=false
```

`-Dneptune=true` (DirectX) downloads a subproject. ChromeOS doesn't use it, and `false` works too for the library; the tested render server was built
with `true`.

Add an rpath for `$PREFIX/lib` to `libvirglrenderer.1.dylib` and `virgl_render_server` if they don't find their
libraries.

## QEMU

Source: [Jerit3787/qemu](https://github.com/Jerit3787/qemu/tree/utm-cocoa-egl-11.2.0), branch `utm-cocoa-egl-11.2.0`, or
upstream 11.2.0 plus the seven patches.

```bash
mkdir build && cd build
PKG_CONFIG_PATH="$PREFIX/lib/pkgconfig:/opt/homebrew/lib/pkgconfig:/opt/homebrew/share/pkgconfig" \
AR=/usr/bin/ar RANLIB=/usr/bin/ranlib \
../configure --prefix="$PREFIX" --target-list=aarch64-softmmu --enable-virglrenderer --enable-opengl \
  --enable-cocoa --disable-pvg --disable-gtk --disable-sdl --disable-spice --disable-docs --disable-werror
ninja && ninja install
```

Use Apple's `ar` and `ranlib`: Homebrew's produced a corrupt binary.

The gtk, SDL, spice and Windows parts of the patch have not been built.

## The folder `work/rauru-vm`

`start-rauru.sh` takes QEMU and its libraries from one folder, so nothing depends on where they were built:

```
bin/qemu-system-aarch64
lib/        libEGL.dylib libGLESv2.dylib libepoxy.0.dylib libvirglrenderer.1.dylib libvulkan.1.dylib
Frameworks/ EGL.framework GLESv2.framework
libexec/virgl_render_server
moltenvk/   libMoltenVK.dylib icd.json      (not in lib/: DYLD_LIBRARY_PATH would win over icd.json)
share/qemu/ QEMU's data files
```

Copy the files there, point their library paths at `@loader_path/../lib` with `install_name_tool`, and sign them again with
`codesign -s -`; QEMU needs its `com.apple.security.hypervisor` entitlement. `icd.json` names `./libMoltenVK.dylib`. Homebrew's
libraries are still used from Homebrew.

## TPM

```bash
brew install swtpm openssl@3
make -C tpm        # make -C tpm test runs its tests
```

The TPM's state is kept in `IMAGE.tpm/`. Copy or delete it together with the image: without it, the accounts in the image can't be opened.

## Guest kernel

Source: ChromiumOS `third_party/kernel`, branch `release-R158-16868.B-chromeos-6.6`, commit `a904fa39a73f`.

```bash
for p in linux-6.6-*.patch; do patch -p1 < "$p"; done
cp config-6.6-rauru .config
make ARCH=arm64 LLVM=1 olddefconfig
make ARCH=arm64 LLVM=1 -j"$(nproc)" Image modules
```

`KERNEL` is the raw `Image`. The config starts from ChromiumOS's `chromiumos-arm64-generic` and adds what a VM needs, large pages, a TPM and the
hardware clock; drivers for MediaTek, Qualcomm and Rockchip chips are off. It was built with Debian's clang 19.

The kernel command line needs `kvm.allow_unsafe_mappings=1`, which `start-rauru.sh` passes. Without it Android stops as soon as it uses GPU
memory.

Install the modules in the guest's `/lib/modules` and run **ChromeOS's own** `depmod`. Debian's wrote an empty
`modules.dep` for `.ko.gz` files, and the guest then had no network.

## Guest programs

These were built in an Ubuntu 24.04 arm64 chroot.

```bash
make -C guest/mac-video libvda.so mac-videod LIBDBUS=/path/to/libdbus-1.so.3
make -C guest/android-memory
make -C guest/linux LIBDBUS=/path/to/libdbus-1.so.3
```

The Venus driver, from Mesa 25.2.8 with `mesa-25.2.8-venus-moltenvk.patch`:

```bash
meson setup bld -Dbuildtype=release -Dvulkan-drivers=virtio -Dgallium-drivers= -Dplatforms=x11,wayland \
  -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=false -Dgles1=disabled -Dgles2=disabled \
  -Dllvm=disabled -Dvideo-codecs=
ninja -C bld src/virtio/vulkan/libvulkan_virtio.so
```

The driver in use was built on the Mac instead, with `zig cc -target aarch64-linux-gnu.2.38` as the compiler in a Meson cross file and `-Dplatforms=`.
That also needs a stub `libdrm.so.2` to link with, and `VK_KHR_display` taken out of `src/vulkan/meson.build` and `src/vulkan/wsi/meson.build`. Keep
`VN_USE_WSI_PLATFORM` on: without it the driver no longer waits for imported fences.

minigbm is patched as a binary, taken from your own image. The script stops if it doesn't find the code it knows (R158 and the R160 beta):

```bash
python3 guest/minigbm/patch.py libminigbm.so.1.0.0 patched.so
```

Android's kernel is patched in the same way, but by `tools/guest_update.py` when it installs the pack, so the kernel itself isn't in the pack.

## The driver pack

`tools/setup.py` and the app put one folder, `work/guest-pack`, into ChromeOS. `guest/pack.json` lists what is in it. Collect the programs in a folder
such as `work/guest-bin`:

| In `work/guest-bin` | From |
|---|---|
| `libvda.so`, `mac-videod`, `vm-reserve-memory`, `linux-launch`, `libvulkan_virtio.so` | "Guest programs" above; strip the Venus driver |
| `modules/` | The kernel's `lib/modules/6.6.147-thp`, after `depmod` as described above |
| `wrappers/virgl_render_server`, `wrappers/arc-prepare-host-generated-dir` | `CGO_ENABLED=0 GOOS=linux GOARCH=arm64 go build -o OUT main.go` in the folders in `guest/wrappers` |
| `libminigbm.so`, and in `mesa/` `libEGL.so.1.4.0`, `libGLESv2.so.2.1.0`, `libglapi.so.0.0.0`, `virtio_gpu_dri.so` | `tools/collect_libs.py`, see below |
| In `mesa/`: `libxshmfence.so.1.0.0`, `libedit.so.2.0.72`, `libffi.so.8.1.4`, `libstdc++.so.6.0.33` | Ubuntu 24.04 arm64: `libxshmfence1`, `libedit2`, `libffi8`, `libstdc++6`. Only the first is needed by the files above; the others are left over |

Chrome's OpenGL files (Mesa 22.0.1) come from the `arm64-generic` ChromiumOS VM image of the same version,
[`chromiumos_base_image.tar.xz`](https://storage.googleapis.com/chromiumos-image-archive/arm64-generic-vm-public/R158-16868.39.0/chromiumos_base_image.tar.xz) (642 MB, 11 GB unpacked).
The official image has only a Mali driver, and the generic one has neither Android nor the programs that run it, so both are needed. minigbm comes from
the ChromeOS image that `guest/source.json` names. Unpack both, then:

```bash
brew install e2fsprogs
tools/collect_libs.py chromeos_16868.39.0_rauru_recovery_*.bin chromiumos_base_image.bin work/guest-bin
tools/make_pack.sh work/guest-pack work/guest-bin
```

After changing anything in the pack, make it again. The app sees that it differs and updates ChromeOS before the next start. Accounts and files are on
another partition and stay as they are.

This list was put together from the tested pack. Building a whole pack from nothing by following it hasn't been tried.

## The app

```bash
app/build.sh
```

This makes `ChromeOS VM.app` in the project's folder. It needs Xcode's command line tools and is signed only for your own Mac. The programs from
Homebrew that it needs are listed in `tools/setup.py`; it says so if one is missing.
