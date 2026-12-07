ROOT := $(CURDIR)
BUILD_DIR ?= $(ROOT)/build
OUT_DIR ?= $(ROOT)/dist
KERNEL_VERSION ?= 6.18.67
BUSYBOX_VERSION ?= 1.37.0
JOBS ?= $(shell getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)

.PHONY: all kernel desktop rootfs iso clean

all: iso

kernel:
	BUILD_DIR="$(BUILD_DIR)" KERNEL_VERSION="$(KERNEL_VERSION)" JOBS="$(JOBS)" "$(ROOT)/scripts/build-kernel.sh"

desktop:
	BUILD_DIR="$(BUILD_DIR)" "$(ROOT)/scripts/build-desktop.sh"

rootfs: desktop
	BUILD_DIR="$(BUILD_DIR)" BUSYBOX_VERSION="$(BUSYBOX_VERSION)" JOBS="$(JOBS)" "$(ROOT)/scripts/build-rootfs.sh"

iso: kernel rootfs
	BUILD_DIR="$(BUILD_DIR)" OUT_DIR="$(OUT_DIR)" "$(ROOT)/scripts/build-iso.sh"

clean:
	rm -rf "$(BUILD_DIR)" "$(OUT_DIR)"
