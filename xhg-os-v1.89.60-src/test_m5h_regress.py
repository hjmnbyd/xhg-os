#!/usr/bin/env python3
"""v1.80 KPTI 修复回归轮：-m 128M 老配置（B 区禁用），linux6 + linux2 抽查。"""
import subprocess, time, sys, os
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

OS = '/root/workspace/projects/2977790/os'
os.chdir(OS)
subprocess.run("pkill -f 'qemu-system-x86'", shell=True)
time.sleep(2)
qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 128M -smp 2 '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_m5h.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
time.sleep(50)
m = Mon()
m.type('boot', delay=0.25)
time.sleep(45)
m.shot('m5h_desktop')
m.type('linux6', delay=0.25)
time.sleep(12)
m.shot('m5h_l6_early')
time.sleep(15)
m.shot('m5h_l6_late')
time.sleep(10)
m.type('linux2', delay=0.25)
time.sleep(12)
m.shot('m5h_l2_early')
time.sleep(15)
m.shot('m5h_l2_late')
m.cmd('quit')
time.sleep(2)
print('M5H DONE')
