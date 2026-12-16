#!/usr/bin/env python3
"""v1.78 验收：musl 常规 UDP socket 路径——getaddrinfo 走标准
socket/sendto/recvfrom 问 slirp DNS(10.0.2.3:53)，不再依赖 500 号后门。"""
import subprocess, time, sys, shutil, os
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

OS = '/root/workspace/projects/2977790/os'
IMG = OS + '/boot/floppy.img'
shutil.copy(IMG, IMG + '.bak2')

subprocess.run("pkill -f 'qemu-system-x86'", shell=True)
time.sleep(2)
qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 128M -smp 2 '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_udns.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
time.sleep(50)                 # 引导到桌面
m = Mon()
m.shot('udns_boot')
m.type('mmkdir /etc', delay=0.25)
time.sleep(1)
m.type('mwrite /etc/resolv.conf nameserver 10.0.2.3', delay=0.25)
time.sleep(1)
m.shot('udns_resolv')
m.type('install 142000 udns', delay=0.25)
time.sleep(1)
m.type('udns', delay=0.25)
time.sleep(15)                 # DNS 查询 + 超时余量
m.shot('udns_result')
m.cmd('quit')
time.sleep(2)
print('UDNS TEST DONE')
