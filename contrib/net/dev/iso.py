#!/usr/bin/env python3
"""Boot the GRUB based ISO in a VM. usage: iso.py <bios|uefi> <default|password> [usb]"""
import os, re, socket, subprocess as sp, sys, time
fw, mode = sys.argv[1:3]; usb = "usb" in sys.argv[3:]; os.chdir("/tmp")
sp.run("ip link add br0 type bridge; ip addr add 10.99.0.1/24 dev br0; ip link set br0 up; ip route replace default dev br0; "
       "ip tuntap add tap0 mode tap; ip link set tap0 master br0 up", shell=True, check=True)
net = "/src/contrib/net/mtnet.py"
w = sp.Popen([net, "watch", "--iface", "br0", "--raw", "--timeout", "60"], stdout=open("watch.log", "w"))
q = sp.Popen(["qemu-system-x86_64", "-enable-kvm", "-cpu", "host", "-smp", "2", "-m", "512", "-display", "none", "-no-reboot",
    *(["-bios", "/usr/share/ovmf/OVMF.fd"] if fw == "uefi" else []), *(["-device", "qemu-xhci", "-drive", "if=none,id=u,format=raw,readonly=on,file=/src/build/x86_64/grub-memtest.iso", "-device", "usb-storage,drive=u,bootindex=0"] if usb
      else ["-cdrom", "/src/build/x86_64/grub-memtest.iso"]),
    "-netdev", "tap,id=n0,ifname=tap0,script=no,downscript=no", "-device", "e1000e,netdev=n0,romfile=", "-monitor", "unix:mon,server,nowait"])
time.sleep(1); m = socket.socket(socket.AF_UNIX); m.connect("mon")
def keys(*names):
    for k in names: m.sendall(f"sendkey {k}\n".encode()); time.sleep(.25)
if mode == "password":
    time.sleep(9 if fw == "uefi" else 6); keys("down", "ret"); time.sleep(1); keys(*"abc123", "ret")
end = time.time() + 40
while time.time() < end and "ev=tick" not in open("watch.log").read(): time.sleep(.5)
r = sp.run([net, "reboot", "--iface", "br0", "--raw", "--mac", "525400123456", "--token", "abc123", "--timeout", "6"], capture_output=True, text=True)
time.sleep(1); log = open("watch.log").read(); q.kill(); w.kill()
print(f"## iso {fw} {mode}{' usb' if usb else ''}: network={'up' if 'status=up' in log else 'NO'} commands={(re.findall('commands=(.*)', log) or ['?'])[0]} remote reboot={'yes' if 'ev=done' in log else 'no'}")
