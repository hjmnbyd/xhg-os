#!/bin/sh
# v1.71 fork 崩溃抓现场：加 -d int,cpu_reset 异常日志
QEMU=/root/workspace/qemu-offline.sh
[ -x /usr/bin/qemu-system-x86_64 ] && QEMU=qemu-system-x86_64
$QEMU -cpu core2duo -m 128M -smp 2 \
  -netdev user,id=n0,hostfwd=tcp:127.0.0.1:18080-:80 -device e1000,netdev=n0,romfile= \
  -object filter-dump,id=f0,netdev=n0,file=/tmp/net.pcap \
  -netdev socket,id=n1,udp=127.0.0.1:4444,localaddr=127.0.0.1:4445 \
  -device e1000,netdev=n1,romfile= \
  -object filter-dump,id=f1,netdev=n1,file=/tmp/netA2.pcap \
  -drive format=raw,file="$(dirname "$0")/boot/floppy.img" \
  -drive format=raw,file="$(dirname "$0")/boot/disk2.img" \
  -display none -monitor unix:/tmp/qmon2,server,nowait \
  -d int,cpu_reset -D /tmp/qdbg.log
