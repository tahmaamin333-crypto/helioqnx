#!/bin/sh
# Boot the HelioQNX image under QEMU. No QNX host and no target hardware needed.
#
#   ./scripts/run-qemu.sh [path/to/helio-x86_64.ifs]
#
# Ctrl-A X quits QEMU. Ctrl-C stops the dashboard inside the image.
set -e

IMAGE=${1:-build/helio-x86_64.ifs}

if [ ! -f "$IMAGE" ]; then
    echo "run-qemu: $IMAGE not found. Run scripts/build.sh first." >&2
    exit 1
fi

if ! command -v qemu-system-x86_64 >/dev/null 2>&1; then
    echo "run-qemu: qemu-system-x86_64 not found. Install QEMU (apt install qemu-system-x86)." >&2
    exit 1
fi

exec qemu-system-x86_64 \
    -kernel "$IMAGE" \
    -m 512M \
    -smp 2 \
    -nographic \
    -serial mon:stdio \
    -no-reboot
