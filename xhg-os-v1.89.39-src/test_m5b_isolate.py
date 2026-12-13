#!/usr/bin/env python3
"""隔离试验：既有动态程序 glibc_dyn 在 -m 1G 下能否正常跑（对照 m5 故障）。"""
import subprocess, time, sys, os
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

OS = '/root/workspace/projects/2977790/os'
os.chdir(OS)
subprocess.run("pkill -f 'qemu-system-x86'", shell=True)
time.sleep(2)
qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 1G -smp 2 '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_m5b.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
time.sleep(50)
m = Mon()
m.type('linux9', delay=0.25)   # glibc_dyn 的 shell 命令（build.sh 21000）
time.sleep(15)
m.shot('m5b_dyn')
m.cmd('quit')
time.sleep(2)
print('DONE')
