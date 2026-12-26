#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Watch and control Memtest86+ machines booted with the "net=<token>[,<port>]" option.

  mtnet.py watch                      follow every machine on this network
  mtnet.py status|skip|reboot         send a command (needs --token)

Only sees machines on the same broadcast domain. The token travels in clear text:
it guards against accidents, not against somebody listening on the network.
"""
import argparse, os, re, secrets, socket, struct, sys, time

FIELD = re.compile(r'(\w+)=("[^"]*"|\S*)')


def parse(data):
    text = data.decode("ascii", "replace").strip()
    if not text.startswith("MTLOG "):
        return None, None
    # The text comes from the network: never let control characters reach the terminal.
    text = "".join(c if c.isprintable() else "?" for c in text)
    return text, {k: v.strip('"') for k, v in FIELD.findall(text)}


class RawReceiver:
    """Receives below the firewall, which often drops broadcasts from 0.0.0.0. Needs CAP_NET_RAW and --iface."""
    def __init__(self, sock, args):
        self.sock, self.port = sock, args.port
        self.raw = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(0x0800))
        self.raw.bind((args.iface, 0x0800))
        self.sendto = sock.sendto

    def settimeout(self, seconds):
        self.timeout = seconds

    def recv(self, size):
        end = time.monotonic() + self.timeout
        while (left := end - time.monotonic()) > 0:
            self.raw.settimeout(left)
            d = self.raw.recv(size)
            ihl = (d[14] & 15) * 4 if len(d) > 42 else 0
            if ihl >= 20 and d[23] == 17 and struct.unpack(">H", d[16 + ihl:18 + ihl])[0] == self.port:
                return d[22 + ihl:14 + struct.unpack(">H", d[16:18])[0]]
        raise socket.timeout


def open_socket(args):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    if args.iface:
        s.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, args.iface.encode())
    s.bind(("", args.port))
    return RawReceiver(s, args) if args.raw else s


def watch(args, s):
    last = {}           # mac -> [time heard, last seq, done, warned]
    log = open(args.log, "a", buffering=1) if args.log else None
    end = time.monotonic() + args.timeout if args.timeout else None

    def out(line):
        line = time.strftime("%Y-%m-%d %H:%M:%S ") + line
        print(line, flush=True)
        if log:
            print(line, file=log)

    s.settimeout(1)
    while end is None or time.monotonic() < end:
        now = time.monotonic()
        for mac, m in last.items():
            if not m[2] and not m[3] and now - m[0] > args.silence:
                m[3] = True
                out(f"[{mac}] WARNING: silent for {args.silence} s (hung, rebooted, or network lost)")
        try:
            text, f = parse(s.recv(2048))
        except socket.timeout:
            continue
        if not text or "mac" not in f or not f.get("seq", "").isdigit():
            continue
        mac, seq = f["mac"], int(f["seq"])
        if args.mac and mac != args.mac:
            continue
        m = last.get(mac)
        if f.get("ev") == "start" or m is None:
            m = last[mac] = [now, seq - 1, False, False]
        if seq == m[1]:
            continue    # the final line is sent more than once
        if seq > m[1] + 1:
            out(f"[{mac}] ({seq - m[1] - 1} line(s) lost)")
        m[0], m[1], m[3] = now, seq, False
        out(f"[{mac}] " + re.sub(r" seq=\d+ mac=\w+$", "", text[6:]))
        if f.get("ev") == "done":
            m[2] = True
            if args.exit_on_done:
                return 0 if f.get("status") == "pass" else 1
    return 3


def command(args, s):
    if not args.token:
        sys.exit("a token is required (--token or MTNET_TOKEN)")
    if args.command != "status" and not args.mac:
        sys.exit(f"--mac is required for {args.command}")
    ident = secrets.token_hex(4)
    message = f"MTCMD {args.token} {args.mac or '*'} {ident} {args.command}".encode()
    end, resend, acked = time.monotonic() + (args.timeout or 20), 0, False
    s.settimeout(0.2)
    while time.monotonic() < end:
        # A machine only looks at the network between two blocks of memory.
        if not acked and time.monotonic() >= resend:
            s.sendto(message, ("255.255.255.255", args.port))
            resend = time.monotonic() + 1
        try:
            text, f = parse(s.recv(2048))
        except socket.timeout:
            continue
        if not text or (args.mac and f.get("mac") != args.mac):
            continue
        if f.get("ev") == "ack" and f.get("id") == ident:
            if not acked:
                print(text)
            acked = True
            if f.get("result") != "ok" or args.command == "skip":
                return 0 if f.get("result") == "ok" else 1
        elif acked:
            print(text)
            if f.get("ev") == {"status": "tick", "reboot": "done"}[args.command]:
                return 0
    print("the command was acknowledged, but its result was not seen" if acked else "no answer", file=sys.stderr)
    return 2


p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
p.add_argument("command", choices=["watch", "status", "skip", "reboot"])
p.add_argument("--port", type=int, default=6686)
p.add_argument("--iface", help="network interface to use, needed if there are several")
p.add_argument("--raw", action="store_true", help="receive below the firewall (root or CAP_NET_RAW, needs --iface)")
p.add_argument("--mac", type=lambda m: m.lower().replace(":", ""), help="only this machine")
p.add_argument("--token", default=os.environ.get("MTNET_TOKEN"))
p.add_argument("--log", help="watch: also append to this file")
p.add_argument("--silence", type=int, default=60, help="watch: warn after this many seconds without news")
p.add_argument("--timeout", type=float, help="give up after this many seconds")
p.add_argument("--exit-on-done", action="store_true", help="watch: stop at the end of the test, status 0 if it passed")
a = p.parse_args()
if a.raw and not a.iface:
    p.error("--raw needs --iface")
sock = open_socket(a)
try:
    sys.exit(watch(a, sock) if a.command == "watch" else command(a, sock))
except KeyboardInterrupt:
    sys.exit(130)
