#!/bin/sh
# v1.53：投屏测试运行——在 run_fast.sh 基础上加 hostfwd 19800→9800，
# 沙箱里的 cast_client.py 敲 127.0.0.1:19800 就到 MiniOS 的 9800。
# 监视器走 telnet:4444（qmon.py 兼容），盘用 floppy_test.img（保 MFS 状态）。
QEMU=/root/workspace/qemu-offline.sh
[ -x /usr/bin/qemu-system-x86_64 ] && QEMU=qemu-system-x86_64
$QEMU -cpu core2duo -m 32M \
  -netdev user,id=n0,hostfwd=tcp:127.0.0.1:19800-:9800,hostfwd=tcp:127.0.0.1:18080-:80 -device e1000,netdev=n0,romfile= \
  -object filter-dump,id=f0,netdev=n0,file=/tmp/net.pcap \
  -netdev socket,id=n1,udp=127.0.0.1:4444,localaddr=127.0.0.1:4445 \
  -device e1000,netdev=n1,romfile= \
  -object filter-dump,id=f1,netdev=n1,file=/tmp/netA2.pcap \
  -drive format=raw,file="$(dirname "$0")/boot/floppy_test.img" \
  -drive format=raw,file="$(dirname "$0")/boot/disk2.img" \
  -display none -monitor telnet:127.0.0.1:4444,server,nowait
