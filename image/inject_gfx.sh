#!/bin/bash
# Overlay R129's Mesa (virtio-gpu/swrast) graphics stack into cherry rootfs so Chrome works on QEMU's virtio-gpu.
set -e
D=/opt/homebrew/opt/e2fsprogs/sbin/debugfs
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "${NO_SPACE_ROOT:-$ROOT}"  # debugfs cannot parse paths with spaces
GFX=work/r129-gfx
LABEL=work/inject/labels/cros_system_file.bin
printf 'u:object_r:cros_system_file:s0\0' > "$LABEL"
run() { $D -w -R "$1" work/cherry-root.img >/dev/null 2>&1; }
put() { # local remote mode
  run "rm $2"; run "write $1 $2"; run "sif $2 mode 0$3"; run "sif $2 uid 0"; run "sif $2 gid 0"
  run "ea_set -f $LABEL $2 security.selinux"
}
# Mesa EGL / GLES replace Mali vendor libs at the current symlink targets
put "$GFX/libEGL.so.1.0.0"      /usr/lib64/libEGL.so.1.4.0      100755
put "$GFX/libGLESv2.so.2.0.0"   /usr/lib64/libGLESv2.so.2.1.0   100755
# libglapi
put "$GFX/libglapi.so.0.0.0"    /usr/lib64/libglapi.so.0.0.0    100755
put "$GFX/libglapi.so.0.0.0"    /usr/lib64/libglapi.so.0        100755
# Mesa DRI megadriver (swrast, kms_swrast and virtio_gpu are the same binary in R129)
run "rm /usr/lib64/dri"; run "mkdir /usr/lib64/dri"
run "sif /usr/lib64/dri mode 040755"; run "sif /usr/lib64/dri uid 0"; run "sif /usr/lib64/dri gid 0"
run "ea_set -f $LABEL /usr/lib64/dri security.selinux"
for drv in swrast_dri.so kms_swrast_dri.so virtio_gpu_dri.so; do
  put "$GFX/dri/swrast_dri.so" "/usr/lib64/dri/$drv" 100755
done
echo "gfx injected"
