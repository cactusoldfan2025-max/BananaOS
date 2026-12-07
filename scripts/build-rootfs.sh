#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
BUILD_DIR=${BUILD_DIR:-"$ROOT/build"}
BUSYBOX_VERSION=${BUSYBOX_VERSION:-1.37.0}
JOBS=${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)}

if [ "$(uname -m)" != x86_64 ]; then
    printf '%s\n' "bananaOS rootfs builds are supported only on x86_64 hosts." >&2
    exit 1
fi

case "$BUSYBOX_VERSION" in
    ''|*[!0-9.]*)
        printf '%s\n' "Invalid BUSYBOX_VERSION: $BUSYBOX_VERSION" >&2
        exit 1
        ;;
esac

for tool in curl tar bzip2 make musl-gcc fakeroot cpio find gzip; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        printf '%s\n' "Missing required build tool: $tool" >&2
        exit 1
    fi
done

DOWNLOAD_DIR="$BUILD_DIR/downloads"
SOURCE_DIR="$BUILD_DIR/sources/busybox-$BUSYBOX_VERSION"
ROOTFS_DIR="$BUILD_DIR/rootfs"
INITRAMFS="$BUILD_DIR/initramfs.cpio.gz"
BUSYBOX_TARBALL="$DOWNLOAD_DIR/busybox-$BUSYBOX_VERSION.tar.bz2"
BUSYBOX_DOWNLOAD_TMP="$BUSYBOX_TARBALL.tmp"
DESKTOP_BIN="$BUILD_DIR/desktop/banana-desktop"

mkdir -p "$DOWNLOAD_DIR" "$BUILD_DIR/sources"
if [ ! -f "$BUSYBOX_TARBALL" ]; then
    curl --fail --location --retry 3 \
        "https://sources.buildroot.net/busybox/busybox-$BUSYBOX_VERSION.tar.bz2" \
        --output "$BUSYBOX_DOWNLOAD_TMP"
    mv "$BUSYBOX_DOWNLOAD_TMP" "$BUSYBOX_TARBALL"
fi

if [ ! -d "$SOURCE_DIR" ]; then
    tar -xjf "$BUSYBOX_TARBALL" -C "$BUILD_DIR/sources"
fi

make -C "$SOURCE_DIR" defconfig
if grep -q '^# CONFIG_STATIC is not set$' "$SOURCE_DIR/.config"; then
    sed -i 's/^# CONFIG_STATIC is not set$/CONFIG_STATIC=y/' "$SOURCE_DIR/.config"
elif ! grep -q '^CONFIG_STATIC=y$' "$SOURCE_DIR/.config"; then
    printf '%s\n' "BusyBox configuration does not expose CONFIG_STATIC." >&2
    exit 1
fi
# The unused legacy traffic-control applet expects CBQ UAPI definitions removed from recent headers.
if grep -q '^CONFIG_TC=y$' "$SOURCE_DIR/.config"; then
    sed -i 's/^CONFIG_TC=y$/# CONFIG_TC is not set/' "$SOURCE_DIR/.config"
fi
make -C "$SOURCE_DIR" -j"$JOBS" \
    CC="musl-gcc -idirafter /usr/include -idirafter /usr/include/x86_64-linux-gnu"

rm -rf "$ROOTFS_DIR"
mkdir -p "$ROOTFS_DIR/bin" "$ROOTFS_DIR/sbin" "$ROOTFS_DIR/etc" \
    "$ROOTFS_DIR/proc" "$ROOTFS_DIR/sys" "$ROOTFS_DIR/dev" \
    "$ROOTFS_DIR/tmp" "$ROOTFS_DIR/root"
make -C "$SOURCE_DIR" install CONFIG_PREFIX="$ROOTFS_DIR"
if [ ! -x "$DESKTOP_BIN" ]; then
    printf '%s\n' "Native desktop binary missing; run 'make desktop' first." >&2
    exit 1
fi
mkdir -p "$ROOTFS_DIR/usr/bin"
install -m 0755 "$DESKTOP_BIN" "$ROOTFS_DIR/usr/bin/banana-desktop"

cat > "$ROOTFS_DIR/init" <<'EOF'
#!/bin/sh
export PATH=/bin:/sbin

mount -t proc proc /proc
mount -t sysfs sysfs /sys

if [ -c /dev/fb0 ] && [ -c /dev/tty0 ]; then
    echo "Starting bananaOS desktop..."
    /usr/bin/banana-desktop
    desktop_status=$?
    echo "Desktop exited with status $desktop_status; starting a shell."
else
    echo "Framebuffer unavailable; starting a shell."
fi

exec /bin/sh
EOF
chmod 0755 "$ROOTFS_DIR/init"

mkdir -p "$BUILD_DIR/iso/boot"
fakeroot sh -c '
    set -eu
    mknod -m 600 "$1/dev/console" c 5 1
    mknod -m 666 "$1/dev/null" c 1 3
    cd "$1"
    find . -print0 | cpio --null --create --format=newc | gzip -9 > "$2"
' sh "$ROOTFS_DIR" "$INITRAMFS"

install -m 0644 "$INITRAMFS" "$BUILD_DIR/iso/boot/initramfs.cpio.gz"
printf 'Built static BusyBox %s initramfs\n' "$BUSYBOX_VERSION"
