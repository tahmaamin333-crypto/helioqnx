# HelioQNX - build for QNX SDP 8.0
#
# The toolchain is QNX's qcc wrapper around GCC, selected per target with -V:
#   gcc_ntox86_64    x86_64 (QEMU or a PC)
#   gcc_ntoaarch64le aarch64 (Raspberry Pi 5)
#
# Source the SDP environment first, for example:
#   source ~/qnx800/qnxsdp-env.sh
#   make CPU=gcc_ntox86_64

ifndef QNX_TARGET
$(error QNX_TARGET is not set. Source the QNX SDP 8.0 environment: source ~/qnx800/qnxsdp-env.sh)
endif

CPU     ?= gcc_ntox86_64
CC       = qcc -V$(CPU)
CFLAGS   = -O2 -g -Wall -Wextra -Wno-unused-parameter -Iinclude
LDLIBS   = -lslog2 -lm

BINARIES = build/helio_core build/helio_acq build/helio_dash build/helio_bench build/helio_probe

all: $(BINARIES)

build:
	@mkdir -p build

build/helio_core: src/helio_core.c include/helio.h | build
	$(CC) $(CFLAGS) -o $@ src/helio_core.c $(LDLIBS)

build/helio_acq: src/helio_acq.c src/helio_sim.c include/helio.h include/helio_sim.h | build
	$(CC) $(CFLAGS) -o $@ src/helio_acq.c src/helio_sim.c $(LDLIBS)

build/helio_dash: src/helio_dash.c include/helio.h | build
	$(CC) $(CFLAGS) -o $@ src/helio_dash.c $(LDLIBS)

build/helio_bench: src/helio_bench.c include/helio.h | build
	$(CC) $(CFLAGS) -o $@ src/helio_bench.c $(LDLIBS)

build/helio_probe: src/helio_probe.c include/helio.h | build
	$(CC) $(CFLAGS) -o $@ src/helio_probe.c $(LDLIBS)

# Bootable image for QEMU (x86_64) or a Raspberry Pi 5 (aarch64).
image: all
	mkifs -v images/helio-$(TARGET).build build/helio-$(TARGET).ifs

TARGET ?= x86_64

clean:
	rm -rf build

.PHONY: all image clean
