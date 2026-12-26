#!/usr/bin/env python3
"""Rehearse UEFI -> BootNext entry with load options (as efibootmgr writes them) -> memtest -> reboot -> BootOrder."""
import json, os, re, struct, subprocess as sp, time
os.chdir("/tmp"); sh = lambda c: sp.run(c, shell=True, check=True, stdout=sp.DEVNULL)
START, SECTORS = 2048, 126976; GUID = "8be4df61-93ca-11d2-aa0d-00e098032b8c"; PART = "11111111-2222-3333-4444-555555555555"
sh(f"truncate -s 64M disk.img; printf 'label: gpt\\nstart={START},size={SECTORS},type=U,uuid={PART}\\n' | sfdisk -q disk.img")
sh(f"truncate -s {SECTORS*512} esp.img; mkfs.vfat -F16 esp.img; mmd -i esp.img ::/EFI ::/EFI/memtest; "
   f"mcopy -i esp.img /src/build/x86_64/mt86plus ::/EFI/memtest/mt86.efi; dd if=esp.img of=disk.img bs=512 seek={START} conv=notrunc status=none")
import uuid
hd = struct.pack("<BBHIQQ", 4, 1, 42, 1, START, SECTORS) + uuid.UUID(PART).bytes_le + b"\x02\x02"
path = "\\EFI\\memtest\\mt86.efi\0".encode("utf-16-le"); fp = struct.pack("<BBH", 4, 4, 4 + len(path)) + path
def entry(name, options):
    dp = hd + fp + b"\x7f\xff\x04\x00"
    return (struct.pack("<IH", 1, len(dp)) + (name + "\0").encode("utf-16-le") + dp + options.encode("utf-16-le")).hex()
var = lambda n, d: {"name": n, "guid": GUID, "attr": 7, "data": d}
json.dump({"version": 2, "variables": [
    var("Boot0000", entry("Normal", "nopause net=normal maxpasses=2 testlist=2")),
    var("Boot0005", entry("Memtest once", "nopause net=secret maxpasses=1 testlist=0,2")),
    var("BootOrder", "0000"), var("BootNext", "0500")]}, open("v.json", "w"))
sh("virt-fw-vars -i /usr/share/OVMF/OVMF_VARS_4M.fd -o vars.fd --set-json v.json")
sh("ip link add br0 type bridge; ip addr add 10.99.0.1/24 dev br0; ip link set br0 up; ip route replace default dev br0; "
   "ip tuntap add tap0 mode tap; ip link set tap0 master br0 up")
w = sp.Popen(["/src/contrib/net/mtnet.py", "watch", "--iface", "br0", "--raw", "--timeout", "58"], stdout=open("watch.log", "w"))
q = sp.Popen(["qemu-system-x86_64", "-enable-kvm", "-cpu", "host", "-smp", "4", "-m", os.environ.get("MEM", "1500"), "-machine", "q35", "-display", "none",
    "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd", "-drive", "if=pflash,format=raw,file=vars.fd",
    "-drive", "file=disk.img,format=raw,if=virtio", "-netdev", "tap,id=n0,ifname=tap0,script=no,downscript=no",
    "-device", "e1000e,netdev=n0,mac=52:54:00:12:34:56", "-serial", "file:serial.log"])
end = time.time() + 57
while time.time() < end and open("watch.log").read().count("ev=done") < 2: time.sleep(1)
q.kill(); w.kill()
print("\n".join(l for l in open("watch.log").read().splitlines() if re.search("ev=(start|net|info mem|test_start|tick|done)|lost|WARN", l)))
print("-- firmware:", re.sub(r"\x1b\[[^A-Za-z]*[A-Za-z]|\x1b=.", "", open("serial.log", errors="replace").read())[-600:])
print("-- vars left:", sp.run("virt-fw-vars -i vars.fd -p | grep -iE 'BootNext|BootOrder'", shell=True, capture_output=True, text=True).stdout)
