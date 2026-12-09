#!/bin/sh
# MiniOS 客户机 VM-B：单网卡，UDP 点对点连路由机 VM-A 的第二块网卡
# 路由机侧：udp=127.0.0.1:4444,localaddr=127.0.0.1:4445
# 客户机侧：udp=127.0.0.1:4445,localaddr=127.0.0.1:4444（正好对调）
QEMU=/root/workspace/qemu-offline.sh
[ -x /usr/bin/qemu-system-x86_64 ] && QEMU=qemu-system-x86_64
# 两台 VM 不能共抢一个镜像的写锁：客户机用独立副本
cp -n "$(dirname "$0")/boot/floppy.img" /tmp/floppyB.img 2>/dev/null
cp -n "$(dirname "$0")/boot/disk2.img" /tmp/disk2B.img 2>/dev/null
$QEMU -cpu core2duo -m 32M \
  -netdev socket,id=n0,udp=127.0.0.1:4445,localaddr=127.0.0.1:4444 \
  -device e1000,netdev=n0,romfile= \
  -object filter-dump,id=fB,netdev=n0,file=/tmp/netB.pcap \
  -drive format=raw,file=/tmp/floppyB.img \
  -drive format=raw,file=/tmp/disk2B.img \
  -display none -monitor unix:/tmp/qmonB,server,nowait
