#!/bin/sh
# usage: hard.sh flood|flood2|error|nonic|link|off
cd /src/contrib/net/dev; A="nopause net=secret log=ttyS0,115200 maxpasses=1"; NIC=e1000e; X=""; T=0,2,4,5,6,7,8
case $1 in
  flood) MEM=192;;
  flood2) MEM=128; NIC=e1000; A="nopause net=secret log=ttyS0,115200 maxpasses=2";;
  error) MEM=192; X="-gdb tcp::1234";; nonic) MEM=128; NIC=rtl8139; T=2,4;;
  link) MEM=128; T=2,4; NIC=e1000e,addr=9; X="-S -netdev user,id=n1 -device e1000,netdev=n1,addr=4";;  # first one has no cable
  off) MEM=128; A="nopause log=ttyS0,115200 maxpasses=1"; T=2,4;;
esac
../mtnet.py watch --timeout 85 --exit-on-done > /tmp/watch.log 2>&1 & W=$!
[ $1 = link ] && ( sleep 1; python3 -c "
import socket,time
s=socket.socket(socket.AF_UNIX); s.connect('/tmp/mon')
for c in ('set_link n1 off','info network','cont'): s.sendall(c.encode()+b'\n'); time.sleep(.2)
print(s.recv(9999).decode()[-400:])" > /tmp/extra.log 2>&1 ) &
./vm.sh x86_64 $NIC bios $MEM "$A testlist=$T" $X >/tmp/qemu.log 2>&1 & Q=$!
[ $1 = flood ] && { sleep 3; ./flood.py 25 > /tmp/extra.log 2>&1; }
[ $1 = flood2 ] && { sleep 1; ./flood.py 50 > /tmp/extra.log 2>&1; }
[ $1 = error ] && { sleep 4; ./inject.py 0x6000000 25 2>&1 | sort | uniq -c > /tmp/extra.log; }
n=0; while kill -0 $Q 2>/dev/null && [ $n -lt ${LIMIT:-75} ]; do sleep 1; n=$((n+1)); done
echo "######## $1: VM ended by itself: $(kill -0 $Q 2>/dev/null && echo NO || echo yes)"; kill $Q 2>/dev/null
[ -s /tmp/watch.log ] && { sleep 1; wait $W; echo "watch exit status: $?"; }; kill $W 2>/dev/null
cat /tmp/extra.log /tmp/qemu.log 2>/dev/null | tail -8
echo "-- network ($(wc -l < /tmp/watch.log) lines)"; grep -E "ev=(start|net|error|tick|done|ack)|lost|WARN" /tmp/watch.log | tail -14
echo "-- serial"; grep -E "ev=(net|done|error)" /tmp/serial.log | cut -c1-170 | tail -8
