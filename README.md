# bananaOS

bananaOS is a standalone operating system project for 64-bit x86 PCs. It is
built from upstream Linux and small, independently built userspace components;
it is not derived from Ubuntu, Debian, Arch, or another Linux distribution.
GitHub Actions and local Linux machines are build hosts only.

## Current milestone: native desktop foundation

The initial build produces a GRUB-bootable ISO containing:

- A pinned upstream Linux LTS kernel built from its vanilla source release for
  `x86_64`, with a simple DRM framebuffer, evdev input, initramfs, and
  networking support.
- A minimal initramfs with statically linked BusyBox and a small `/init` that
  mounts `/proc` and `/sys`, then launches the C desktop when a framebuffer is
  present (otherwise it falls back to a shell).
- A statically linked C desktop that draws directly to `/dev/fb0` and reads
  keyboard/mouse events from `/dev/input`. It does not depend on a browser,
  X11, Wayland, or a desktop toolkit.
- A GRUB menu with graphical desktop and serial rescue-shell entries.

The desktop has an original banana-branded translucent menu bar, ocean-inspired
wallpaper, bottom dock, draggable app windows, light/dark appearance, and
starter interfaces for Peel Files, Notes, Bunch Terminal, Compass, and System
Settings. This is an early native desktop, not a pixel-for-pixel copy of
another operating system. Persistent storage, a full init system, richer
graphics/input support, and fully featured native applications remain future
work.

## Build

On an x86_64 Linux build host, install the tools used by the build scripts:

```sh
sudo apt-get update
sudo apt-get install -y build-essential bc bison flex libssl-dev libelf-dev \
  linux-libc-dev musl-tools cpio fakeroot xz-utils bzip2 curl tar perl \
  grub-pc-bin grub-common xorriso mtools
```

Then build the ISO:

```sh
./build.sh
```

The result is `dist/bananaOS-x86_64.iso`. Individual Make targets are available:

```sh
make kernel  # Fetch and build the pinned upstream kernel
make desktop # Build the native C framebuffer desktop
make rootfs  # Build the static BusyBox initramfs
make iso     # Build all components and package the bootable ISO
```

## Native desktop

The desktop is implemented in C in `desktop/banana-desktop.c`. Build just the
native framebuffer program with:

```sh
make desktop
```

The binary is written to `build/desktop/banana-desktop` and is included in the
initramfs when you build the ISO. In QEMU, use the graphical GRUB entry to
launch the desktop; the serial entry opens a rescue shell. Dock apps are
initial interfaces: the terminal accepts a small set of built-in demo
commands, while live browsing and persistent files are not implemented yet.

Build outputs and downloaded sources are kept under `build/`; the final ISO is
written under `dist/`. `KERNEL_VERSION`, `BUSYBOX_VERSION`, `JOBS`, `BUILD_DIR`,
and `OUT_DIR` can be overridden on the `make` command line. The default kernel
is pinned for repeatability; update that version deliberately when refreshing
the upstream LTS baseline.

## QEMU smoke test

With QEMU installed, boot the ISO using either a graphical display or serial.
The GRUB menu defaults to the graphical desktop; select the serial rescue
entry for the `-nographic` invocation:

```sh
qemu-system-x86_64 -m 1024 -cdrom dist/bananaOS-x86_64.iso
qemu-system-x86_64 -m 1024 -nographic -cdrom dist/bananaOS-x86_64.iso
```

The graphical entry starts the C desktop. The serial entry starts a rescue
shell. Networking drivers are compiled into the kernel, but network
configuration and userspace tools are not yet provided.

## GitHub Actions

`.github/workflows/build-iso.yml` builds the ISO on an x86_64 GitHub-hosted
Linux runner and uploads `bananaOS-x86_64.iso` as a workflow artifact.

## Repository layout

```text
.
├── .github/workflows/build-iso.yml
├── desktop/
│   └── banana-desktop.c
├── Makefile
├── README.md
├── build.sh
└── scripts/
    ├── build-iso.sh
    ├── build-desktop.sh
    ├── build-kernel.sh
    └── build-rootfs.sh
```
