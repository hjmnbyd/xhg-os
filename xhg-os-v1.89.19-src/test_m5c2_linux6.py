#!/usr/bin/env python3
"""隔离试验2b：linux6 在 -m 1G 下对照。救援账本已记 fail_count=1，
开机先进救援台，先敲 boot 回桌面（v1.77 销账），再跑 linux6。"""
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
        '> /tmp/qemu_m5c2.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
time.sleep(50)
m = Mon()
m.shot('m5c2_state1')          # 救援台或桌面
m.type('boot', delay=0.25)     # 救援台：回正常引导；桌面：unknown command 无害
time.sleep(45)
m.shot('m5c2_state2')          # 应到桌面
m.type('linux6', delay=0.25)
time.sleep(30)
m.shot('m5c2_linux6')
m.cmd('quit')
time.sleep(2)
print('M5C2 DONE')
