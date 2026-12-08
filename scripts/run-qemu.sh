#!/bin/sh
# Boot the HelioQNX QEMU image. No QNX host and no target hardware needed.
#
#   ./scripts/run-qemu.sh [path/to/disk-qemu]
#
# Build the disk image first with ./qemu-image/mkimage.sh.
# QNX 8.0 x86_64 needs -cpu max: with QEMU's default CPU the guest hangs in the
# boot loader. Ctrl-A X quits QEMU.
set -e

IMAGE=${1:-$(cd "$(dirname "$0")/.." && pwd)/qemu-image/work/output/disk-qemu}

if [ ! -f "$IMAGE" ]; then
    echo "run-qemu: $IMAGE not found. Run ./qemu-image/mkimage.sh first." >&2
    exit 1
fi

if ! command -v qemu-system-x86_64 >/dev/null 2>&1; then
    echo "run-qemu: qemu-system-x86_64 not found. Install QEMU (apt install qemu-system-x86)." >&2
    exit 1
fi

exec qemu-system-x86_64 \
    -accel tcg \
    -cpu max \
    -m 1024 \
    -smp 2 \
    -drive "file=$IMAGE,format=raw,if=ide" \
    -nographic \
    -no-reboot \
    -nic none
