#!/bin/sh
# MiniOS 运行配置：内存 16MB，磁盘 64MB + 第二块盘 32MB
# CPU 型号：core2duo（2006 年经典双核，支持 64 位）
# 限速：icount shift=10 ≈ 每 1024ns 一条指令 ≈ 0.98M 条/秒（1 MHz 级）
# QEMU 用离线包装（沙箱重置后也能跑，见 /root/workspace/qemu-offline.sh）
QEMU=/root/workspace/qemu-offline.sh
[ -x /usr/bin/qemu-system-x86_64 ] && QEMU=qemu-system-x86_64
$QEMU -cpu core2duo -m 128M -smp 2 -icount shift=10,sleep=on \
  -netdev user,id=n0 -device e1000,netdev=n0,romfile= \
  -drive format=raw,file="$(dirname "$0")/boot/floppy.img" \
  -drive format=raw,file="$(dirname "$0")/boot/disk2.img" \
  -drive format=raw,file="$(dirname "$0")/boot/disk3.img" \
  -display none -monitor unix:/tmp/qmon,server,nowait
