#!/usr/bin/env python3
"""v1.80 KPTI 影子 B 区同步修复验证轮：linux6 在 -m 1G，-smp 2。"""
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
        '> /tmp/qemu_m5g.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
time.sleep(50)
m = Mon()
m.type('boot', delay=0.25)     # 救援台销账回桌面
time.sleep(45)
m.shot('m5g_desktop')
m.type('linux6', delay=0.25)
time.sleep(12)
m.shot('m5g_early')
time.sleep(15)
m.shot('m5g_mid')
time.sleep(30)
m.shot('m5g_late')
time.sleep(20)
m.shot('m5g_final')
m.cmd('quit')
time.sleep(2)
print('M5G DONE')
