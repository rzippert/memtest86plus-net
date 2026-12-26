#!/usr/bin/env python3
"""Flood the VM with valid, malformed and random broadcast frames for <seconds>."""
import os, random, socket, struct, sys, time
s = socket.socket(socket.AF_PACKET, socket.SOCK_RAW); s.bind(("br0", 0))
random.seed(1); n = 0; end = time.time() + float(sys.argv[1]); B = b"\xff" * 6
def frame(payload, port=6686, ulen=None, iplen=None, ihl=0x45, frag=0, good=True):
    udp = struct.pack(">HHHH", 1, port, 8 + len(payload) if ulen is None else ulen, 0) + payload
    ip = bytearray(struct.pack(">BBHHHBBH4s4s", ihl, 0, 20 + len(udp) if iplen is None else iplen, 0, frag, 9, 17, 0, b"\n\0\0\1", B[:4]))
    c = sum(struct.unpack(">10H", ip)); c = (c & 65535) + (c >> 16); c = (c & 65535) + (c >> 16)
    ip[10:12] = struct.pack(">H", (~c & 65535) if good else 0x1234)
    return B + b"\2\0\0\0\0\1" + b"\x08\0" + bytes(ip) + udp
while time.time() < end:
    r = random.random(); junk = os.urandom(random.choice((1, 60, 200, 1400)))
    f = (frame(junk) if r < .3 else frame(b"MTCMD secret * " + junk[:200]) if r < .4 else frame(junk, ulen=65535) if r < .5
         else frame(junk, iplen=65535) if r < .6 else frame(junk, ihl=0x4f) if r < .65 else frame(junk, ulen=3) if r < .7
         else frame(junk, frag=0x2000) if r < .75 else frame(junk, good=False) if r < .8 else B + os.urandom(random.randint(8, 1500)))
    try: s.send(f); n += 1
    except OSError: time.sleep(.001)
    if n % 20 == 0: time.sleep(.0005)
print("frames sent:", n)
