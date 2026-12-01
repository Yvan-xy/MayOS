# MayOS development environment.
#
# Build it for linux/amd64 (scripts/dev.sh does this) so the same image works
# on Intel and Apple Silicon hosts (the latter run it through Rosetta) and so
# x86 packages such as gnu-efi and OVMF can be installed directly later on.
FROM debian:bookworm

RUN apt-get update \
 && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
        make gcc binutils nasm \
        qemu-system-x86 \
        python3 \
 && rm -rf /var/lib/apt/lists/*

WORKDIR /mayos
