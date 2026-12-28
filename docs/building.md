# Building

These are the settings used for the tested build, taken from its build files. The whole sequence has not been
repeated from scratch on a clean machine.

## Host libraries

| Component | Source | Commit |
|---|---|---|
| virglrenderer 1.3 | [Jerit3787/virglrenderer](https://github.com/Jerit3787/virglrenderer/tree/metal-es30-msaa), branch `metal-es30-msaa` | based on `dd0652b` |
| ANGLE (Metal) | [utmapp/WebKit](https://github.com/utmapp/WebKit), `Source/ThirdParty/ANGLE` | `ed78ab6e1a` |
| MoltenVK | [utmapp/MoltenVK](https://github.com/utmapp/MoltenVK) | `b5680e3` |
| libepoxy | [utmapp/libepoxy](https://github.com/utmapp/libepoxy) | `bf98587` |
| Vulkan-Loader | [osy/Vulkan-Loader](https://github.com/osy/Vulkan-Loader) | `6df8690` |

Everything goes in one prefix. The scripts expect `/private/tmp/gpu-build/prefix`; set `GPU_PREFIX` to use another.
macOS can clear `/private/tmp`, so choose another place or keep a copy. The binaries have the prefix path built in.

virglrenderer:

```bash
meson setup build --prefix="$PREFIX" --buildtype=release -Dvenus=true -Dneptune=true \
  -Drender-server-mode=process -Dvulkan-dload=false -Dtests=false
```

Add an rpath for `$PREFIX/lib` to `libvirglrenderer.1.dylib` and `virgl_render_server` if they don't find their
libraries.

## QEMU

Source: [Jerit3787/qemu](https://github.com/Jerit3787/qemu/tree/utm-cocoa-egl-11.1.3), branch `utm-cocoa-egl-11.1.3`, or
upstream 11.1.3 plus the patch.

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

## Guest kernel

Source: ChromiumOS `third_party/kernel`, 5.15 branch, commit `d8271724728f` (5.15.213, the R158 kernel).

```bash
patch -p1 < linux-5.15-udmabuf-keep-memfd.patch
cp config-5.15.213-thp .config
make ARCH=arm64 LLVM=1 olddefconfig
make ARCH=arm64 LLVM=1 -j"$(nproc)" Image modules
```

`KERNEL` is the raw `Image`. Compared with Google's config, large pages are on, and debug info, BTF and the 32-bit vDSO
are off. It was built with Debian's clang 19.

Install the modules in the guest's `/lib/modules/5.15.213-thp` and run **ChromeOS's own** `depmod`. Debian's wrote an empty
`modules.dep` for `.ko.gz` files, and the guest then had no network.

## Lavapipe

ChromeOS's render server loaded Ubuntu 24.04's Lavapipe here, so the patch is built against that package in an Ubuntu
24.04 arm64 chroot (`apt-get source mesa`, LLVM 20):

```bash
patch -p1 < mesa-25.2.8-lavapipe-virtgpu.patch
meson setup bld --prefix=/usr --libdir=lib64 -Dbuildtype=release -Db_ndebug=true \
  -Dvulkan-drivers=swrast -Dgallium-drivers=llvmpipe -Dplatforms=x11,wayland -Dllvm=enabled -Dshared-llvm=enabled \
  -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=false -Dgles1=disabled -Dgles2=disabled \
  -Dgallium-va=disabled -Dgallium-rusticl=false -Dvideo-codecs= -Dvalgrind=disabled -Dlibunwind=disabled
ninja -C bld src/gallium/targets/lavapipe/libvulkan_lvp.so
```

Ubuntu 24.04's Meson was too old for this source; Meson 1.7 worked. Strip the library, then install it as
`/usr/lib64/libvulkan_lvp.so` in the guest. Its dependencies, including LLVM 20, must be there too.
