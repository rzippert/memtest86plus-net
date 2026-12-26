#!/bin/sh
# Boot build/<arch>/mt86plus in a VM on a private bridge, inside the container.
# usage: vm.sh <arch> <nic model> <bios|uefi> <memory MB> <command line> [extra qemu options]
ARCH=$1 NIC=$2 FW=$3 MEM=$4 CMD=$5; shift 5
ip link add br0 type bridge && ip addr add 10.99.0.1/24 dev br0 && ip link set br0 up
ip route add default dev br0 2>/dev/null || ip route replace default dev br0
ip tuntap add tap0 mode tap && ip link set tap0 master br0 up
[ "$FW" = uefi ] && BIOS="-bios /usr/share/ovmf/OVMF.fd"
exec qemu-system-x86_64 -enable-kvm -cpu host -smp ${SMP:-2} -m "$MEM" $BIOS -display none -no-reboot \
    -netdev tap,id=n0,ifname=tap0,script=no,downscript=no -device "$NIC",netdev=n0,mac=52:54:00:12:34:56 \
    -serial file:/tmp/serial.log -monitor unix:/tmp/mon,server,nowait \
    -kernel /src/build/$ARCH/mt86plus -append "$CMD" "$@"
