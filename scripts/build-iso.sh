#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
BUILD_DIR=${BUILD_DIR:-"$ROOT/build"}
OUT_DIR=${OUT_DIR:-"$ROOT/dist"}
ISO_ROOT="$BUILD_DIR/iso"

for tool in grub-mkrescue xorriso; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        printf '%s\n' "Missing required ISO tool: $tool" >&2
        exit 1
    fi
done

if [ ! -s "$ISO_ROOT/boot/vmlinuz" ] || [ ! -s "$ISO_ROOT/boot/initramfs.cpio.gz" ]; then
    printf '%s\n' "Kernel or initramfs missing; run 'make kernel rootfs' first." >&2
    exit 1
fi

mkdir -p "$ISO_ROOT/boot/grub" "$OUT_DIR"
cat > "$ISO_ROOT/boot/grub/grub.cfg" <<'EOF'
serial --unit=0 --speed=115200 --word=8 --parity=no --stop=1
terminal_input console serial
terminal_output console serial

set timeout=5
set default=0

menuentry "bananaOS (x86_64, graphical console)" {
    linux /boot/vmlinuz console=tty0
    initrd /boot/initramfs.cpio.gz
}

menuentry "bananaOS (x86_64, serial console)" {
    linux /boot/vmlinuz console=ttyS0,115200n8 init=/bin/sh
    initrd /boot/initramfs.cpio.gz
}
EOF

grub-mkrescue -o "$OUT_DIR/bananaOS-x86_64.iso" "$ISO_ROOT"
printf 'Created %s\n' "$OUT_DIR/bananaOS-x86_64.iso"
