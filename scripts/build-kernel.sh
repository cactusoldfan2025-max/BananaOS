#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
BUILD_DIR=${BUILD_DIR:-"$ROOT/build"}
KERNEL_VERSION=${KERNEL_VERSION:-6.18.67}
JOBS=${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)}

if [ "$(uname -m)" != x86_64 ]; then
    printf '%s\n' "bananaOS kernel builds are supported only on x86_64 hosts." >&2
    exit 1
fi

case "$KERNEL_VERSION" in
    ''|*[!0-9.]*|.*|*..*|*.)
        printf '%s\n' "Invalid KERNEL_VERSION: $KERNEL_VERSION" >&2
        exit 1
        ;;
esac

KERNEL_MAJOR=${KERNEL_VERSION%%.*}
if [ "$KERNEL_MAJOR" = "$KERNEL_VERSION" ]; then
    printf '%s\n' "Invalid KERNEL_VERSION: $KERNEL_VERSION" >&2
    exit 1
fi

for tool in curl tar xz make gcc flex bison bc perl; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        printf '%s\n' "Missing required build tool: $tool" >&2
        exit 1
    fi
done

DOWNLOAD_DIR="$BUILD_DIR/downloads"
SOURCE_DIR="$BUILD_DIR/sources/linux-$KERNEL_VERSION"
KERNEL_BUILD_DIR="$BUILD_DIR/kernel"
KERNEL_TARBALL="$DOWNLOAD_DIR/linux-$KERNEL_VERSION.tar.xz"
KERNEL_DOWNLOAD_TMP="$KERNEL_TARBALL.tmp"

mkdir -p "$DOWNLOAD_DIR" "$BUILD_DIR/sources" "$KERNEL_BUILD_DIR"
if [ ! -f "$KERNEL_TARBALL" ]; then
    curl --fail --location --retry 3 \
        "https://cdn.kernel.org/pub/linux/kernel/v$KERNEL_MAJOR.x/linux-$KERNEL_VERSION.tar.xz" \
        --output "$KERNEL_DOWNLOAD_TMP"
    mv "$KERNEL_DOWNLOAD_TMP" "$KERNEL_TARBALL"
fi

if [ ! -d "$SOURCE_DIR" ]; then
    tar -xJf "$KERNEL_TARBALL" -C "$BUILD_DIR/sources"
fi

make -C "$SOURCE_DIR" O="$KERNEL_BUILD_DIR" ARCH=x86_64 x86_64_defconfig
"$SOURCE_DIR/scripts/config" --file "$KERNEL_BUILD_DIR/.config" \
    --enable BLK_DEV_INITRD \
    --enable RD_GZIP \
    --enable DEVTMPFS \
    --enable DEVTMPFS_MOUNT \
    --enable PROC_FS \
    --enable SYSFS \
    --enable TMPFS \
    --enable VT \
    --enable VT_CONSOLE \
    --enable FRAMEBUFFER_CONSOLE \
    --enable DRM \
    --enable DRM_SIMPLEDRM \
    --enable DRM_FBDEV_EMULATION \
    --enable FB \
    --enable INPUT \
    --enable INPUT_EVDEV \
    --enable INPUT_KEYBOARD \
    --enable KEYBOARD_ATKBD \
    --enable INPUT_MOUSE \
    --enable MOUSE_PS2 \
    --enable SERIO \
    --enable SERIO_I8042 \
    --enable EFI \
    --enable EFI_STUB \
    --enable SERIAL_8250 \
    --enable SERIAL_8250_CONSOLE \
    --enable NET \
    --enable INET \
    --enable ETHERNET \
    --enable E1000 \
    --enable VIRTIO \
    --enable VIRTIO_PCI \
    --enable VIRTIO_NET
make -C "$SOURCE_DIR" O="$KERNEL_BUILD_DIR" ARCH=x86_64 olddefconfig
for option in CONFIG_DRM_SIMPLEDRM CONFIG_DRM_FBDEV_EMULATION CONFIG_FB \
    CONFIG_INPUT_EVDEV CONFIG_KEYBOARD_ATKBD CONFIG_MOUSE_PS2; do
    if ! grep -q "^$option=y$" "$KERNEL_BUILD_DIR/.config"; then
        printf 'Required kernel option was not enabled: %s\n' "$option" >&2
        exit 1
    fi
done
make -C "$SOURCE_DIR" O="$KERNEL_BUILD_DIR" ARCH=x86_64 -j"$JOBS" bzImage

mkdir -p "$BUILD_DIR/iso/boot"
install -m 0644 "$KERNEL_BUILD_DIR/arch/x86/boot/bzImage" \
    "$BUILD_DIR/iso/boot/vmlinuz"
printf 'Built Linux %s for x86_64\n' "$KERNEL_VERSION"
