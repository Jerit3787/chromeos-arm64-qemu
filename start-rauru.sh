#!/bin/bash
# Start ChromeOS (rauru, kernel 6.6) in QEMU 11.2.0 with the Mac's GPU, sound, battery, video decoder and encoder, and a TPM.
# Everything it needs is in this folder (work/rauru-vm), except Homebrew's libraries and swtpm.
# Its layout is in docs/building.md.
#   ./start-rauru.sh                       images/chromeos.bin
#   ./start-rauru.sh IMAGE NAME            another image; also VM_MEM, VM_SMP, KERNEL, SSH_PORT, TPM (0 = none)
#   MOLTENVK=moltenvk-patched ./start-rauru.sh   MoltenVK with patches/moltenvk-b5680e3-missing-descriptor-set.patch
set -euo pipefail
cd -P "$(dirname "$0")"; R="$(pwd -P)"; V="${VM_FILES:-$R/work/rauru-vm}"
IMAGE="${1:-images/chromeos.bin}"; NAME="${2:-chromeos}"; KERNEL="${KERNEL:-work/vmlinuz-r158-6.6.G}"; SSH_PORT="${SSH_PORT:-9555}"; QEMU="${QEMU:-$V/bin/qemu-system-aarch64}"
for f in "$IMAGE" "$KERNEL" "$QEMU"; do [[ -e "$f" ]] || { echo "missing: $f" >&2; exit 1; }; done
# Two VMs on one image would damage it.
if P=$(lsof -t -- "$IMAGE" 2>/dev/null); then echo "$IMAGE is already in use (process $(echo $P)); the VM is probably running." >&2; exit 1; fi
if [[ -f "run/$NAME.pid" ]] && ps -o command= -p "$(cat "run/$NAME.pid")" 2>/dev/null | grep -q -- "-name $NAME "; then echo "VM '$NAME' is already running." >&2; exit 1; fi

# root= is the partition ID that tools/setup.py and image/make_hybrid.py leave in the image; change it if yours differs.
# 4 KiB stage 2 pages for virtio-gpu blobs; cros_boot_epoch is read by /etc/init/zz-fixclock.conf; the hardware ID is made up.
APPEND="init=/sbin/init rootwait ro noresume loglevel=7 noinitrd console=ttyAMA0 cros_debug root=PARTUUID=2bf73fd4-b34a-854b-8292-31f6ca028bbc kvm.allow_unsafe_mappings=1 cros_boot_epoch=$(date +%s)"
export DYLD_FRAMEWORK_PATH="$V/Frameworks" DYLD_LIBRARY_PATH="$V/lib" RENDER_SERVER_EXEC_PATH="$V/libexec/virgl_render_server"
# MoltenVK isn't in lib/: DYLD_LIBRARY_PATH would win over the path in icd.json.
export VK_DRIVER_FILES="$V/${MOLTENVK:-moltenvk}/icd.json"; export VK_ICD_FILENAMES="$VK_DRIVER_FILES"
export ANGLE_DEFAULT_PLATFORM=metal VIRGL_LOG_FILE="$R/logs/$NAME-virgl.log" VIRGL_LOG_LEVEL="${VIRGL_LOG_LEVEL:-info}"
mkdir -p logs run; : > "$VIRGL_LOG_FILE"; : > "logs/$NAME-serial.log"
rm -f "run/$NAME"{-monitor.sock,-qmp.sock,.pid,-serial.sock,-serial-ctl.sock,-tpm.sock}

TPM_ARGS=()
if [[ "${TPM:-1}" != 0 ]]; then  # its state belongs to the image, so it's kept next to it
  "${CROS_TPM:-tpm/cros-tpm}" --state "$IMAGE.tpm" --socket "run/$NAME-tpm.sock" > "logs/$NAME-tpm.log" 2>&1 & TPM_PID=$!
  for _ in $(seq 50); do [[ -S "run/$NAME-tpm.sock" ]] && break; sleep 0.1; done
  [[ -S "run/$NAME-tpm.sock" ]] || { echo "the TPM didn't start:" >&2; cat "logs/$NAME-tpm.log" >&2; exit 1; }
  TPM_ARGS=(-chardev "socket,id=chrtpm,path=run/$NAME-tpm.sock" -tpmdev emulator,id=tpm0,chardev=chrtpm -device tpm-tis-device,tpmdev=tpm0,ppi=off)
fi

# The mouse goes in and out of the window by itself, and two or more fingers on the trackpad reach ChromeOS's touchpad.
INPUT=(); if grep -aq virtio-touchpad-pci "$QEMU"; then COCOA_EXTRA="${COCOA_EXTRA-,auto-release=on,trackpad=on}"; INPUT=(-device virtio-touchpad-pci); fi
CPU_SPEED=(); if grep -aq "qemu,mac-cpu" "$QEMU"; then CPU_SPEED=(-device mac-cpu); fi  # the speed of the Mac's processor
# "removable" keeps ChromeOS from updating itself, which would replace the drivers; add-ons still install.
"$QEMU" -L "$V/share/qemu" -name "$NAME" \
  -M "virt,virtualization=on,x-chromeos-hwid=QEMU TEST 8335" -accel hvf,ipa-granule-size=0x1000 -cpu host,pauth=off \
  -smp "${VM_SMP:-8}" -m "${VM_MEM:-8G}" -kernel "$KERNEL" -append "$APPEND" \
  -vga none -device virtio-gpu-gl-pci,venus=on,blob=on,hostmem=2G,xres=2560,yres=1600 -display "cocoa,gl=es${COCOA_EXTRA:-}" \
  -device qemu-xhci -device usb-kbd -device usb-mouse ${INPUT[@]+"${INPUT[@]}"} \
  -device virtio-scsi-pci,id=scsi -device "scsi-hd,drive=hd,rotation_rate=1${DISK_EXTRA-,removable=on}" -drive "if=none,id=hd,file=$IMAGE,format=raw,cache=writeback" \
  -device virtio-net-pci,netdev=eth0 -netdev "user,id=eth0,ipv6=off,hostfwd=tcp:127.0.0.1:$SSH_PORT-:22" -device virtio-rng-pci \
  -audiodev coreaudio,id=snd0 -device virtio-sound-pci,audiodev=snd0,streams=1 -device goldfish-battery,usable-percent=97 ${CPU_SPEED[@]+"${CPU_SPEED[@]}"} \
  -device virtio-serial-pci -device mac-video-port ${TPM_ARGS[@]+"${TPM_ARGS[@]}"} \
  -serial "unix:run/$NAME-serial.sock,server=on,wait=off" -monitor "unix:run/$NAME-monitor.sock,server,nowait" -qmp "unix:run/$NAME-qmp.sock,server,nowait" \
  > "logs/$NAME-gpu.log" 2>&1 &
Q=$!; echo $Q > "run/$NAME.pid"
/usr/bin/python3 tools/serial_bridge.py "run/$NAME-serial.sock" "logs/$NAME-serial.log" "run/$NAME-serial-ctl.sock" > /dev/null 2>&1 &
echo $! > "run/$NAME-serial-bridge.pid"
sleep 2; kill -0 $Q 2>/dev/null || { kill ${TPM_PID:-} 2>/dev/null || true; echo "VM '$NAME' didn't start:" >&2; head -20 "logs/$NAME-gpu.log" >&2; exit 1; }
echo "VM '$NAME' started (process $Q). SSH: ssh -i testing_rsa -p $SSH_PORT root@127.0.0.1"
