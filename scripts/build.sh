#!/bin/sh
# Build every HelioQNX binary and the QEMU boot image in one step.
#
#   source ~/qnx800/qnxsdp-env.sh
#   ./scripts/build.sh
set -e

if [ -z "$QNX_TARGET" ]; then
    echo "build: QNX_TARGET is not set." >&2
    echo "build: source the QNX SDP 8.0 environment first, e.g. source ~/qnx800/qnxsdp-env.sh" >&2
    exit 1
fi

CPU=${CPU:-x86_64}
TARGET=${TARGET:-x86_64}
HELIO_BUILD=$(pwd)/build
export CPU TARGET HELIO_BUILD

make CPU=gcc_ntox86_64
mkifs -v images/helio-$TARGET.build build/helio-$TARGET.ifs

echo
echo "image: build/helio-$TARGET.ifs"
echo "run:   ./scripts/run-qemu.sh"
