#!/usr/bin/env python3
"""v1.74.1 销账修复验证：干净开机 → shell → linuxsch → 复查镜像完整性"""
import subprocess, time, os, sys, struct
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

OUT = '/root/workspace/projects/2977790/.tmp/v1741'
os.makedirs(OUT, exist_ok=True)
os.chdir('/root/workspace/projects/2977790/os')
subprocess.run("pkill -f '^/usr/bin/qemu-system'", shell=True); time.sleep(2)

qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 128M -smp 2 '
        '-icount shift=10,sleep=on '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_v1741.log 2>&1 &')
subprocess.run(qcmd, shell=True)
time.sleep(4)
m = Mon(); time.sleep(1)

def shot(name):
    m.cmd('screendump %s/%s.ppm' % (OUT, name)); time.sleep(0.8)

# fail_count=0 → fresh boot：1 秒 R 菜单 → 体检（应过）→ 内核 → shell
for i, w in enumerate([10, 12, 15]):
    time.sleep(w)
    shot('boot_%d' % i)
    print('boot shot', i, flush=True)

# 进 shell 后跑 linuxsch（wait4 定性：真回归还是假回归）
m.type('linuxsch', delay=0.15)
print('typed linuxsch', flush=True)
for i in range(10):
    time.sleep(20)
    shot('sch_%d' % i)
    print('sch shot', i, flush=True)

print('DONE-QEMU-STILL-ALIVE')
