#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
BUILD_DIR=${BUILD_DIR:-"$ROOT/build"}

if [ "$(uname -m)" != x86_64 ]; then
    printf '%s\n' "bananaOS desktop builds are supported only on x86_64 hosts." >&2
    exit 1
fi

if ! command -v musl-gcc >/dev/null 2>&1; then
    printf '%s\n' "Missing required build tool: musl-gcc (install musl-tools)." >&2
    exit 1
fi

mkdir -p "$BUILD_DIR/desktop"
# musl-gcc omits Ubuntu's Linux UAPI include directories from its default sysroot.
musl-gcc -std=c11 -O2 -Wall -Wextra -static \
    -idirafter /usr/include \
    -idirafter /usr/include/x86_64-linux-gnu \
    "$ROOT/desktop/banana-desktop.c" -lm \
    -o "$BUILD_DIR/desktop/banana-desktop"
printf 'Built native bananaOS framebuffer desktop\n'
