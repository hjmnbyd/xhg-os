#!/bin/sh
cd /root/workspace/projects/2977790/os
Q="qemu-system-x86_64"
[ -x /usr/bin/qemu-system-x86_64 ] || Q=/root/workspace/qemu-offline.sh
$Q -cpu core2duo -m 16M \
  -netdev user,id=n0 -device e1000,netdev=n0,romfile= \
  -drive format=raw,file=./boot/floppy.img \
  -drive format=raw,file=./boot/disk2.img \
  -display none -monitor telnet:127.0.0.1:4444,server,nowait \
  -d int -D /tmp/int.log
