#!/bin/bash
# OBSOLETE: for the old cherry/R129 images with kernel 5.15, which are no longer supported. Use start-rauru.sh.
# Simple launcher (no GPU acceleration): boot a ChromiumOS/ChromeOS arm64 disk image under QEMU/HVF on Apple Silicon.
# Based on ChromiumOS chromite/lib/vm.py arm64 args, adapted to HVF + virtio-gpu.
set -euo pipefail
cd "$(dirname "$0")"

IMAGE="${1:-images/cros-r129-arm64-test.bin}"
NAME="${2:-vm}"
MEM="${VM_MEM:-6G}"
SMP="${VM_SMP:-4}"
ACCEL="${ACCEL:-hvf}"
CPU="${CPU:-host,pauth=off}"
KERNEL="${KERNEL:-}"
APPEND="${APPEND:-init=/sbin/init rootwait ro noresume loglevel=7 noinitrd console=ttyAMA0 cros_debug root=PARTUUID=2bf73fd4-b34a-854b-8292-31f6ca028bbc}"
FORMAT="${IMAGE_FORMAT:-raw}"
VNC="${VNC:-0}"
VNC_PORT="${VNC_PORT:-0}"
if [[ "$IMAGE" == *.qcow2 ]]; then FORMAT=qcow2; fi

mkdir -p logs run
rm -f "run/${NAME}-monitor.sock" "run/${NAME}-qmp.sock" "run/${NAME}.pid" "logs/${NAME}-serial.log"

if [[ "$VNC" == "1" ]]; then
  VNC_PASSWORD="${VNC_PASSWORD:-}"
  if [[ -n "$VNC_PASSWORD" ]]; then
    VNC_PW_B64=$(printf '%s' "$VNC_PASSWORD" | base64)
    SECRET_ARGS=(-object "secret,id=vncpw,data=${VNC_PW_B64},format=base64")
    DISPLAY_ARGS=(-vnc "127.0.0.1:${VNC_PORT},password-secret=vncpw")
  else
    SECRET_ARGS=()
    DISPLAY_ARGS=(-vnc "127.0.0.1:${VNC_PORT}")
  fi
else
  SECRET_ARGS=()
  DISPLAY_ARGS=(-display none)
fi
if [[ -n "$KERNEL" ]]; then
  BOOT_ARGS=(-kernel "$KERNEL" -append "$APPEND")
else
  BOOT_ARGS=(-bios edk2-aarch64-code.fd)
fi
# shellcheck disable=SC2086
qemu-system-aarch64 \
  -name "$NAME" \
  -M "virt${MACHINE_EXTRA:+,$MACHINE_EXTRA}" -accel "$ACCEL" -cpu "$CPU" -smp "$SMP" -m "$MEM" \
  "${BOOT_ARGS[@]}" \
  -device virtio-gpu-pci \
  -device qemu-xhci -device usb-kbd -device usb-tablet \
  -device virtio-scsi-pci,id=scsi \
  -device scsi-hd,drive=hd,rotation_rate=1 \
  -drive if=none,id=hd,file="$IMAGE",format="$FORMAT",cache=writeback \
  -device virtio-net-pci,netdev=eth0 \
  -netdev "user,id=eth0,hostfwd=tcp:127.0.0.1:${SSH_PORT:-9555}-:22" \
  -device virtio-rng-pci \
  -serial "file:logs/${NAME}-serial.log" \
  "${SECRET_ARGS[@]}" \
  "${DISPLAY_ARGS[@]}" \
  -monitor "unix:run/${NAME}-monitor.sock,server,nowait" \
  -qmp "unix:run/${NAME}-qmp.sock,server,nowait" \
  -daemonize -pidfile "run/${NAME}.pid" \
  ${QEMU_EXTRA:-}

echo "VM '$NAME' started (pid $(cat "run/${NAME}.pid")); serial log: logs/${NAME}-serial.log; SSH: ssh -i testing_rsa -p ${SSH_PORT:-9555} root@127.0.0.1"
