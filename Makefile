# Infusion Guardian — top-level build (QNX SDP 8.0)
#
# Usage:
#   source <sdp>/qnxsdp-env.sh
#   make            cross-compile all components for x86_64
#   make image      build the QEMU boot image (mkqnximage)
#   make run        boot the image in QEMU (serial console on stdio)
#   make clean
#
# Target architecture defaults to x86_64 (QEMU). aarch64le (Raspberry Pi 5)
# is a stretch goal: make CPU=aarch64le

CPU        ?= x86_64
QCC_TARGET ?= gcc_nto$(CPU)
QCC        ?= qcc
QCCFLAGS   := -V$(QCC_TARGET) -Wall -Wextra -O2 -g

BUILD_DIR  := build/$(CPU)
COMPONENTS := hello pumpctl guardian injector dashboard

BINS := $(foreach c,$(COMPONENTS),$(BUILD_DIR)/$(c))

.PHONY: all image run clean
all: $(BINS)

$(BUILD_DIR)/%: src/%/%.c | $(BUILD_DIR)
	$(QCC) $(QCCFLAGS) -o $@ $<

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

# Boot image: mkqnximage assembles a QEMU-bootable disk image from the
# profile in build/qemu-x86_64.build plus the binaries above.
# (Exact profile flags get pinned during the pipeline milestone.)
image: all
	mkqnximage --type=qemu --buildfile=build/qemu-x86_64.build \
	           --bindir=$(BUILD_DIR) --output=build/qemu-ifs.img

run: image
	./scripts/run-qemu.sh build/qemu-ifs.img

clean:
	rm -rf build/x86_64 build/aarch64le build/qemu-ifs.img
