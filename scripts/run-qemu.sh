#!/bin/sh
# run-qemu.sh - boot the Infusion Guardian QEMU image.
# Serial console on stdio; the scripted demo runs at end of startup.
# No KVM on the dev VM, so this is TCG emulation. With KVM available,
# add -accel kvm for near-native speed.
# Usage: ./scripts/run-qemu.sh [disk-image]  (default vm/output/disk-qemu)
set -e
IMG="${1:-vm/output/disk-qemu}"
exec qemu-system-x86_64 \
    -cpu max \
    -smp 2 \
    -m 512M \
    -drive file="$IMG",format=raw,if=ide \
    -nographic \
    -serial mon:stdio
