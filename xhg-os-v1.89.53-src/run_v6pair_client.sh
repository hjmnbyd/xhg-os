#!/bin/sh
# v1.39：IPv6 双机测试——客户机 VM-C：单网卡 UDP 点对点，独立 MAC
QEMU=/root/workspace/qemu-offline.sh
[ -x /usr/bin/qemu-system-x86_64 ] && QEMU=qemu-system-x86_64
cp -n "$(dirname "$0")/boot/floppy.img" /tmp/floppyC.img 2>/dev/null
cp -n "$(dirname "$0")/boot/disk2.img" /tmp/disk2C.img 2>/dev/null
$QEMU -cpu core2duo -m 32M \
  -netdev socket,id=n0,udp=127.0.0.1:4455,localaddr=127.0.0.1:4454 \
  -device e1000,netdev=n0,mac=52:54:00:00:00:0C,romfile= \
  -drive format=raw,file=/tmp/floppyC.img \
  -drive format=raw,file=/tmp/disk2C.img \
  -display none -monitor unix:/tmp/qmonC,server,nowait
