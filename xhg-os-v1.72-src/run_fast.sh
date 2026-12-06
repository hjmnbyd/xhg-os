#!/bin/sh
# MiniOS 全速运行（不限速）：CPU core2duo，内存 128MB（v1.71），磁盘 64MB + 第二块盘
# v1.2：挂 e1000 虚拟网卡（romfile= 空 = 不要 PXE 启动固件），slirp 提供 NAT+DHCP
# v1.35：hostfwd 把沙箱 18080 端口转发到 MiniOS 的 80——外面 curl 能敲到自家服务器
# QEMU 用离线包装（沙箱重置后也能跑，见 /root/workspace/qemu-offline.sh）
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
  -display none -monitor unix:/tmp/qmon2,server,nowait
