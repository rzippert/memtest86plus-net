#!/usr/bin/env python3
"""Corrupt guest physical memory through QEMU's gdb stub (-gdb tcp::1234), to simulate bad RAM."""
import socket, sys, time
def packet(s, body):
    s.sendall(b"$" + body + b"#%02x" % (sum(body) & 255)); s.settimeout(3); r = b""
    while b"#" not in r: r += s.recv(4096)
    s.sendall(b"+"); return r
s = socket.create_connection(("127.0.0.1", 1234))
packet(s, b"?"); print(packet(s, b"Qqemu.PhyMemMode:1"))
for i in range(int(sys.argv[2])):
    print(packet(s, b"M%x,4:deadbeef" % int(sys.argv[1], 0)))
    s.sendall(b"$c#63"); time.sleep(0.4); s.sendall(b"\x03"); s.settimeout(3)
    r = b""
    while b"#" not in r: r += s.recv(4096)
    s.sendall(b"+")
packet(s, b"D")
