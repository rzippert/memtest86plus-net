# Building and testing the network reporting

    docker build --target dev     -t mt86net-dev contrib/net/dev
    docker build --target aarch64 -t mt86net-arm contrib/net/dev
    contrib/net/dev/build.sh                          # x86_64, i586, aarch64

The ISO, in the `mt86net-dev` container, from `build/x86_64`: `make GRUB_CFG=net grub-iso`.

The VM tests run in the `mt86net-dev` container, with the repository in `/src` and `--cap-add NET_ADMIN
--cap-add NET_RAW --device /dev/net/tun --device /dev/kvm`:

| Script | What it tests |
|---|---|
| `smoke.sh` | log and commands: BIOS and UEFI, 32 and 64 bits, both emulated controllers |
| `hard.sh` | flood of valid and malformed frames, injected memory error, no supported controller, no link |
| `bootnext.py` | start from a UEFI boot entry, with `BootNext` |
| `grubonce.py` | `once.sh`, including damaged and missing files. Needs the `grub.cfg` of a btrfs based system in `/w` |
| `iso.py` | the ISO, as a CD or USB stick, with and without a password |

`diag/` runs `system/net.c` as a program under a minimal Linux, on the real controller, and logs all register
accesses. This is how the driver was debugged where no virtual machine can help.
