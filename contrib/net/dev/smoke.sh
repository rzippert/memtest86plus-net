#!/bin/sh
# usage: smoke.sh <arch> <nic> <bios|uefi> <MB>  -- log, status, skip, wrong token, reboot
T="$1-$2-$3-$4MB"; cd /src/contrib/net/dev
./vm.sh "$1" "$2" "$3" "$4" "nopause net=secret log=ttyS0,115200" >/tmp/qemu.log 2>&1 & Q=$!
sleep 1
../mtnet.py watch --timeout 55 --exit-on-done > /tmp/watch.log 2>&1 & W=$!
n=0; until grep -q "ev=tick" /tmp/watch.log || [ $n -gt 35 ]; do sleep 1; n=$((n+1)); done
M="--mac 52:54:00:12:34:56"
{ echo "-- status"; ../mtnet.py status --token secret --timeout 8 | tail -3
  echo "-- wrong token"; ../mtnet.py reboot $M --token errado --timeout 3
  echo "-- wrong mac";   ../mtnet.py reboot --mac 52:54:00:00:00:01 --token secret --timeout 3
  echo "-- alive after wrong ones: $(kill -0 $Q 2>/dev/null && echo yes || echo NO)"
  echo "-- skip"; ../mtnet.py skip $M --token secret --timeout 8; sleep 1
  echo "-- reboot"; ../mtnet.py reboot $M --token secret --timeout 8; } > /tmp/cmd.log 2>&1
sleep 2; echo "-- VM exited: $(kill -0 $Q 2>/dev/null && echo NO || echo yes)" >> /tmp/cmd.log
kill $W $Q 2>/dev/null
echo "######## $T"; tail -3 /tmp/qemu.log; head -14 /tmp/watch.log; echo ...; tail -4 /tmp/watch.log; cat /tmp/cmd.log; echo "serial lines: $(grep -c MTLOG /tmp/serial.log)"
