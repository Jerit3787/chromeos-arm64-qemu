#!/bin/bash
# OBSOLETE: for the old cherry/R129 images with kernel 5.15, which are no longer supported. Use start-rauru.sh.
# GPU-accelerated launcher: QEMU 11.1.3 (nested-virt HVF + ported UTM cocoa EGL/Metal display)
# + virglrenderer 1.3 (virgl+venus) + ANGLE(Metal) + MoltenVK.
# Build prefix lives in /private/tmp/gpu-build/prefix (see docs/building.md); override with GPU_PREFIX. Display is a native Cocoa window (gl=es via ANGLE).
set -euo pipefail
cd "$(dirname "$0")"

IMAGE="${1:-images/chromeos.bin}"
NAME="${2:-chromeos}"
MEM="${VM_MEM:-6G}"
SMP="${VM_SMP:-8}"
CPU="${CPU:-host,pauth=off}"
KERNEL="${KERNEL:-work/vmlinuz-r158-thp2.A}"
APPEND="${APPEND:-init=/sbin/init rootwait ro noresume loglevel=7 noinitrd console=ttyAMA0 cros_debug root=PARTUUID=2bf73fd4-b34a-854b-8292-31f6ca028bbc}"
# This kernel finds no RTC, so give the guest the host's time (used by guest/init/zz-fixclock.conf).
APPEND="$APPEND cros_boot_epoch=$(date +%s)"
HOSTMEM="${GPU_HOSTMEM:-2G}"
MACHINE_EXTRA="${MACHINE_EXTRA-virtualization=on}"

P="${GPU_PREFIX:-/private/tmp/gpu-build/prefix}"
QEMU="${QEMU_BIN:-$P/bin/qemu-system-aarch64}"
[[ -x "$QEMU" ]] || { echo "missing $QEMU (GPU stack not built?)" >&2; exit 1; }

# 4 KiB stage 2 pages: ChromeOS maps virtio-gpu blobs at 4 KiB granularity, which HVF's
# default 16 KiB granule can't map. Skipped for binaries without the property.
ACCEL="hvf"
if grep -q "ipa-granule-size" "$QEMU"; then ACCEL="hvf,ipa-granule-size=0x1000"; fi

export DYLD_FRAMEWORK_PATH="$P/Frameworks"
export DYLD_LIBRARY_PATH="$P/lib"
export VK_DRIVER_FILES="$P/share/vulkan/icd.d/MoltenVK_icd.json"
export VK_ICD_FILENAMES="$VK_DRIVER_FILES"
export XDG_DATA_DIRS="$P/share:/usr/local/share:/usr/share"
export ANGLE_DEFAULT_PLATFORM="${ANGLE_DEFAULT_PLATFORM:-metal}"
export VIRGL_LOG_FILE="$PWD/logs/virgl.log"
export VIRGL_LOG_LEVEL="${VIRGL_LOG_LEVEL:-info}"
mkdir -p logs run
: > "$VIRGL_LOG_FILE"
rm -f "run/${NAME}-monitor.sock" "run/${NAME}-qmp.sock" "run/${NAME}.pid" "run/${NAME}-serial.sock" "run/${NAME}-serial-ctl.sock"
: > "logs/${NAME}-serial.log"
: > "logs/${NAME}-gpu.log"

"$QEMU" \
  -L "$P/share/qemu" \
  -name "$NAME" \
  -M "${MACHINE:-virt}${MACHINE_EXTRA:+,$MACHINE_EXTRA}" -accel "$ACCEL" -cpu "$CPU" -smp "$SMP" -m "$MEM" \
  -kernel "$KERNEL" -append "$APPEND" \
  -vga none \
  -device "virtio-gpu-gl-pci,venus=on,blob=on,hostmem=${HOSTMEM},xres=${GPU_XRES:-2560},yres=${GPU_YRES:-1600}" \
  -display cocoa,gl=es \
  -device qemu-xhci -device usb-kbd -device usb-mouse \
  -device virtio-scsi-pci,id=scsi \
  -device scsi-hd,drive=hd,rotation_rate=1 \
  -drive if=none,id=hd,file="$IMAGE",format=raw,cache=writeback \
  -device virtio-net-pci,netdev=eth0 \
  -netdev "user,id=eth0,hostfwd=tcp:127.0.0.1:${SSH_PORT:-9555}-:22" \
  -device virtio-rng-pci \
  -serial "unix:run/${NAME}-serial.sock,server=on,wait=off" \
  -monitor "unix:run/${NAME}-monitor.sock,server,nowait" \
  -qmp "unix:run/${NAME}-qmp.sock,server,nowait" \
  > "logs/${NAME}-gpu.log" 2>&1 &
QEMU_PID=$!
/usr/bin/python3 tools/serial_bridge.py "run/${NAME}-serial.sock" "logs/${NAME}-serial.log" "run/${NAME}-serial-ctl.sock" >/dev/null 2>&1 &
echo $! > "run/${NAME}-serial-bridge.pid"
echo "$QEMU_PID" > "run/${NAME}.pid"

sleep 2
if kill -0 "$(cat "run/${NAME}.pid")" 2>/dev/null; then
  echo "VM '$NAME' started (gpu, pid $(cat "run/${NAME}.pid")); gpu log: logs/${NAME}-gpu.log; SSH: ssh -i testing_rsa -p ${SSH_PORT:-9555} root@127.0.0.1"
else
  echo "VM '$NAME' failed to start; see logs/${NAME}-gpu.log" >&2
  head -20 "logs/${NAME}-gpu.log" >&2
  exit 1
fi
