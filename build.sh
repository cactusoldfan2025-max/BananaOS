#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

if [ "$(uname -m)" != x86_64 ]; then
    printf '%s\n' "bananaOS builds are supported only on x86_64 hosts." >&2
    exit 1
fi

if [ "$#" -eq 0 ]; then
    set -- iso
fi

exec make -C "$ROOT" "$@"
