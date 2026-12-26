#!/bin/sh
# In the container: /src = repository, /w = static busybox + the modules needed to reach the ESP.
# ESP=<UUID of the ESP> build.sh writes /w/diag.img
set -e; T=$(mktemp -d); mkdir -p $T/r/bin $T/r/proc $T/r/sys $T/r/dev; cd $T
for v in 0; do mkdir b$v; cp /src/system/net.c b$v/net_under_test.c; cp /src/system/net.h /src/contrib/net/dev/diag/nettest.c b$v/
  for h in heap memrw memsize pci vmem; do : > b$v/$h.h; done
  printf "#include_next <string.h>\n" > b$v/string.h; printf "#include_next <unistd.h>\n" > b$v/unistd.h
  gcc -O1 -Wall -Wno-unused-function -static -DARCH_BITS=64 -DNET_VARIANT=$v $CFLAGS -o r/nettest$v b$v/nettest.c; done
cp /w/busybox r/bin/; cp /w/*.ko r/; grub-editenv r/once1.env create; grub-editenv r/once1.env set mt_once=1
echo "${ESP:?}" > r/esp-uuid
install -m 755 /src/contrib/net/dev/diag/init r/init
(cd r; find . | cpio -o -H newc 2>/dev/null | gzip -9) > /w/${OUT:-diag.img}; ls -l /w/${OUT:-diag.img}
