#!/bin/sh
# v1.39：IPv6 双机测试——服务器机 VM-D：单网卡 UDP 点对点，独立 MAC
QEMU=/root/workspace/qemu-offline.sh
[ -x /usr/bin/qemu-system-x86_64 ] && QEMU=qemu-system-x86_64
cp -n "$(dirname "$0")/boot/floppy.img" /tmp/floppyD.img 2>/dev/null
cp -n "$(dirname "$0")/boot/disk2.img" /tmp/disk2D.img 2>/dev/null
$QEMU -cpu core2duo -m 32M \
  -netdev socket,id=n0,udp=127.0.0.1:4454,localaddr=127.0.0.1:4455 \
  -device e1000,netdev=n0,mac=52:54:00:00:00:0D,romfile= \
  -drive format=raw,file=/tmp/floppyD.img \
  -drive format=raw,file=/tmp/disk2D.img \
  -display none -monitor unix:/tmp/qmonD,server,nowait
