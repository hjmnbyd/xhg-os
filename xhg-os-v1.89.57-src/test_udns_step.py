#!/usr/bin/env python3
"""v1.78 逐步打点实测：裸 socket/sendto/poll/recvfrom 定位断点"""
import subprocess, time, sys
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

OS = '/root/workspace/projects/2977790/os'

subprocess.run("pkill -f 'qemu-system-x86'", shell=True)
time.sleep(2)
qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 128M -smp 2 '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-netdev user,id=n0 -device e1000,netdev=n0,romfile= '
        '-display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_udns3.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
time.sleep(50)
m = Mon()
m.type('mmkdir /etc', delay=0.25)
time.sleep(1)
m.type('mwrite /etc/resolv.conf nameserver 10.0.2.3', delay=0.25)
time.sleep(1)
m.type('install 145000 udnsstep', delay=0.25)
time.sleep(1)
m.type('udnsstep', delay=0.25)
time.sleep(15)
m.shot('udns_step_result')
m.cmd('quit')
time.sleep(2)
print('UDNS STEP DONE')
