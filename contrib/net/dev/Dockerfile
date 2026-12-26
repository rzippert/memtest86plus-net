# Build and VM-test environment for the network reporting prototype.
# gcc-multilib and the aarch64 cross compiler conflict, hence the two targets.
FROM ubuntu:24.04 AS base
RUN apt-get update && apt-get install -y --no-install-recommends build-essential git \
    && git config --system --add safe.directory '*'

FROM base AS aarch64
RUN apt-get install -y --no-install-recommends gcc-aarch64-linux-gnu binutils-aarch64-linux-gnu libc6-dev-arm64-cross

FROM base AS dev
RUN apt-get install -y --no-install-recommends gcc-multilib dosfstools mtools xorriso \
    qemu-system-x86 ovmf iproute2 tcpdump python3 python3-virt-firmware fdisk btrfs-progs grub-common cpio grub-pc-bin grub-efi-amd64-bin \
    && cd /tmp && apt-get download grub-efi-amd64-signed && dpkg -x grub-efi-amd64-signed_*.deb /grub && rm *.deb
