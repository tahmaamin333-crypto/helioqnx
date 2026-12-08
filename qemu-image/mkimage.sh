#!/bin/sh
# Build a bootable QEMU x86_64 image that runs HelioQNX on QNX 8.0.
#
#   source ~/qnx800/qnxsdp-env.sh
#   ./scripts/build.sh            # qcc builds the binaries
#   ./qemu-image/mkimage.sh       # mkqnximage builds a bootable disk image
#   ./scripts/run-qemu.sh         # boots it
#
# mkqnximage assembles a complete QNX disk (startup, procnto, drivers, a shell)
# and lets you drop extra files into the boot filesystem. QNX's own QEMU target
# is the supported way to boot 8.0 under QEMU: the IFS is 64-bit, so QEMU's
# -kernel multiboot loader (32-bit only) cannot start it directly.
set -e

if [ -z "$QNX_HOST" ]; then
    echo "mkimage: QNX_HOST is not set." >&2
    echo "mkimage: source the QNX SDP 8.0 environment first, e.g. source ~/qnx800/qnxsdp-env.sh" >&2
    exit 1
fi

TOP=$(cd "$(dirname "$0")/.." && pwd)
WORK=${WORK:-$TOP/qemu-image/work}
FILES=$WORK/local/files
SNIPPETS=$WORK/local/snippets

for b in helio_core helio_acq helio_dash helio_probe; do
    if [ ! -x "$TOP/build/$b" ]; then
        echo "mkimage: $TOP/build/$b is missing. Run ./scripts/build.sh first." >&2
        exit 1
    fi
done

mkdir -p "$FILES" "$SNIPPETS"
cp "$TOP"/build/helio_core "$TOP"/build/helio_acq "$TOP"/build/helio_dash "$TOP"/build/helio_probe "$FILES"/

# Files to add to the boot filesystem, as target=host lines.
cat > "$SNIPPETS/ifs_files.custom" <<SNIP
/proc/boot/helio_core=$FILES/helio_core
/proc/boot/helio_acq=$FILES/helio_acq
/proc/boot/helio_dash=$FILES/helio_dash
/proc/boot/helio_probe=$FILES/helio_probe
SNIP

# What to start once the system is up: core, then probe, then acquisition,
# then the dashboard, in dependency order.
cat > "$SNIPPETS/post_start.custom" <<'SNIP'
echo "--- HelioQNX: starting resource manager, acquisition, dashboard ---"
helio_core -t 15 -n 10 &
waitfor /dev/helio/stats 10
helio_probe
helio_acq -r 20 &
sleep 2
helio_dash &
SNIP

# mkqnximage lives in the SDP's host/common/bin; the environment also puts it
# on PATH, so prefer that.
MKQNXIMAGE=${MKQNXIMAGE:-$(command -v mkqnximage || echo "$QNX_HOST/../../common/bin/mkqnximage")}
if [ ! -x "$MKQNXIMAGE" ]; then
    echo "mkimage: mkqnximage not found (looked on PATH and in $QNX_HOST/../../common/bin)" >&2
    exit 1
fi

cd "$WORK"
"$MKQNXIMAGE" --type=qemu --arch=x86_64 \
    --noprompt --data-size=256 --clean --force

echo
echo "image: $WORK/output/disk-qemu"
echo "run:   $TOP/scripts/run-qemu.sh $WORK/output/disk-qemu"
