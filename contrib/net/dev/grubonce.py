#!/usr/bin/env python3
"""Rehearse once.sh with a real, btrfs based, grub.cfg (in /w). The "kernel" of the normal entry is memtest with other options."""
import os, re, subprocess as sp, sys, time
case = sys.argv[1]; os.chdir("/tmp"); sh = lambda c: sp.run(c, shell=True, check=True, stdout=sp.DEVNULL, stderr=sp.STDOUT)
ESP, MT = "1234-ABCD", "/src/build/x86_64/mt86plus"
cfg = open("/w/grub.cfg").read(); ROOT = re.search(r"root=UUID=([0-9a-f-]{36})", cfg).group(1)
cfg = re.sub(r"(?m)^(\s*linux\s.*)$", r"\1 nopause net=normal maxpasses=2 testlist=2", cfg)
cfg = cfg.replace("set timeout=30", "set timeout=2")   # only to save time here
os.makedirs("root/boot/grub"); os.makedirs("esp/EFI/BOOT"); os.makedirs("esp/EFI/ubuntu")
open("root/boot/grub/grub.cfg", "w").write(cfg)
for k in set(re.findall(r"/boot/(vmlinuz\S+)", cfg)): sh(f"cp {MT} root/boot/{k}")
for k in set(re.findall(r"/boot/(initrd\S+)", cfg)): open(f"root/boot/{k}", "wb").write(b"\0" * 4096)
sh("grub-editenv root/boot/grub/grubenv create")
sh("cp /grub/usr/lib/grub/x86_64-efi-signed/grubx64.efi.signed esp/EFI/BOOT/BOOTX64.EFI")
open("esp/EFI/ubuntu/grub.cfg", "w").write(f"search.fs_uuid {ROOT} root hd0,gpt2 \nset prefix=($root)'/boot/grub'\nconfigfile $prefix/grub.cfg\n")
once = f"ONCE_TEST=1 ESP=/tmp/esp ESP_UUID={ESP} GRUB_DIR=/tmp/root/boot/grub /src/contrib/net/once.sh "
sh(once + f"install {MT} 'nopause net=secret maxpasses=1 testlist=0,2'"); sh(once + "arm")
if case.startswith("chain"):    # chain-ok, chain-fail: driver test first, memtest only if it succeeds
    sh(f"cp /d/{case}.img esp/EFI/memtest/diag.img; cp /d/vmlinuz-* esp/EFI/memtest/vmlinuz; grub-editenv esp/EFI/memtest/once.env set mt_once=2")
    open("root/boot/grub/custom.cfg", "w").write(open("/src/contrib/net/dev/diag/grub-chain.cfg").read().replace("@MEM@", "1000M").replace("@ESP@", ESP)
        .replace("@OPTIONS@", "nopause net=secret maxpasses=1 testlist=0,2"))
if case == "broken": open("esp/EFI/memtest/mt86.efi", "wb").write(os.urandom(200000))
if case == "missing": os.remove("esp/EFI/memtest/mt86.efi")
if case == "disarmed": sh("grub-editenv esp/EFI/memtest/once.env set mt_once=0")
if case == "badenv": open("esp/EFI/memtest/once.env", "w").write("mt_once=1\n")
sh("truncate -s 700M disk.img; printf 'label: gpt\\nstart=2048,size=126976,type=U\\nstart=131072,size=1228800\\n' | sfdisk -q disk.img")
sh(f"truncate -s {126976*512} e.img; mkfs.vfat -F32 -i {ESP.replace('-','')} e.img; mcopy -s -i e.img esp/EFI ::/; dd if=e.img of=disk.img bs=512 seek=2048 conv=notrunc")
sh(f"truncate -s {1228800*512} r.img; mkfs.btrfs -q -U {ROOT} --rootdir root r.img; dd if=r.img of=disk.img bs=1M seek=64 conv=notrunc")
sh("cp /usr/share/OVMF/OVMF_VARS_4M.fd vars.fd; ip link add br0 type bridge; ip addr add 10.99.0.1/24 dev br0; ip link set br0 up; "
   "ip route replace default dev br0; ip tuntap add tap0 mode tap; ip link set tap0 master br0 up")
w = sp.Popen(["/src/contrib/net/mtnet.py", "watch", "--iface", "br0", "--raw", "--timeout", "88"], stdout=open("watch.log", "w"))
q = sp.Popen(["qemu-system-x86_64", "-enable-kvm", "-cpu", "host", "-smp", "2", "-m", "1200", "-machine", "q35", "-display", "none",
    "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd", "-drive", "if=pflash,format=raw,file=vars.fd",
    "-drive", "file=disk.img,format=raw,if=none,id=d", "-device", "ide-hd,drive=d,bootindex=0", "-netdev", "tap,id=n0,ifname=tap0,script=no,downscript=no",
    "-device", "e1000e,netdev=n0,mac=52:54:00:12:34:56,romfile=", "-serial", "file:serial.log", "-monitor", "unix:mon,server,nowait"])
print("start", time.strftime("%T")); end = time.time() + 85; want = 3 if case in ("ok", "chain-ok") else 2   # keep going after the first normal boot, to catch loops
while time.time() < end and open("watch.log").read().count("ev=done") < want: time.sleep(1)
import socket
m = socket.socket(socket.AF_UNIX); m.connect("mon"); m.sendall(b"screendump /out/%s.ppm\n" % case.encode()); time.sleep(1)
q.kill(); w.kill()
if case.startswith("chain"):
    sh("dd if=disk.img of=e2.img bs=512 skip=2048 count=126976"); print(sp.run("mtype -i e2.img ::/EFI/memtest/diag.txt", shell=True, capture_output=True, text=True).stdout)
runs = re.findall(r"ev=done passes=(\d) .*status=(\w+)", open("watch.log").read())
print(f"## {case}: boots =", " -> ".join("MEMTEST" if p == "1" else "normal" for p, s in runs) or "NOTHING")
print("\n".join(l[11:120] for l in open("watch.log").read().splitlines() if re.search("ev=(start|done)", l)), "| end", time.strftime("%T"))
if not runs: print(re.sub(r"\x1b\[[^A-Za-z]*[A-Za-z]", "", open("serial.log", errors="replace").read())[-900:])
