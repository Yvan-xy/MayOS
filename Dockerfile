# MayOS development environment.
#
# Built for linux/amd64 (scripts/dev.sh does this) so the same image works
# on Intel and Apple Silicon hosts (the latter run it through Rosetta).
#
#   x86      gcc -m32, nasm, qemu-system-i386 (BIOS)
#   aarch64  aarch64-linux-gnu-gcc, qemu-system-aarch64 with edk2 (UEFI)
#            firmware, mtools for the EFI system partition, Limine
FROM debian:bookworm

RUN apt-get update \
 && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
        make gcc binutils nasm \
        gcc-aarch64-linux-gnu binutils-aarch64-linux-gnu \
        qemu-system-x86 qemu-system-arm qemu-efi-aarch64 \
        mtools \
        python3 \
        ca-certificates curl \
 && rm -rf /var/lib/apt/lists/*

# Limine, the UEFI boot loader for aarch64: a pinned release, checked
# against the sha256 published with it. Only BOOTAA64.EFI is kept. The
# protocol header the kernel compiles against is in the source tree
# (src/arch/aarch64/include/limine.h).
ARG LIMINE_VERSION=12.11.3
ARG LIMINE_SHA256=1bd3116e73f58024abd4b288e6045aa5b2b74a3be5326820c7b06a0a9a6d30e6
RUN curl -fsSL -o /tmp/limine.tar.gz \
        https://github.com/Limine-Bootloader/Limine/releases/download/v${LIMINE_VERSION}/limine-binary.tar.gz \
 && echo "${LIMINE_SHA256}  /tmp/limine.tar.gz" | sha256sum -c - \
 && mkdir -p /tmp/limine /opt/limine \
 && tar -xzf /tmp/limine.tar.gz -C /tmp/limine \
 && find /tmp/limine -name BOOTAA64.EFI -exec cp {} /opt/limine/ \; \
 && find /tmp/limine -maxdepth 2 -name 'LICENSE*' -exec cp {} /opt/limine/ \; \
 && test -f /opt/limine/BOOTAA64.EFI \
 && rm -rf /tmp/limine /tmp/limine.tar.gz

WORKDIR /mayos
