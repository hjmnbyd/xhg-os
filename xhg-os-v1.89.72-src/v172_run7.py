#!/usr/bin/env python3
import subprocess, time, sys
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon
subprocess.run(['pkill','-f','qemu-system-x86_64']); time.sleep(2)
qcmd=('/root/workspace/qemu-offline.sh -cpu core2duo -m 128M -smp 2 '
      '-drive format=raw,file=boot/floppy.img '
      '-drive format=raw,file=boot/disk2.img '
      '-display none -monitor unix:/tmp/qmon2,server,nowait '
      '> /tmp/qemu_v172r7.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd='/root/workspace/projects/2977790/os')
time.sleep(5)
m=Mon()
m.shot('r7_prompt')
m.cmd('sendkey n')
for i in (1,2,3,5,8,12,18,25):
    time.sleep(i if i in (1,2) else (3 if i==3 else (5 if i==5 else (4 if i==8 else (4 if i==12 else (6 if i==18 else 7)))))) if False else None
# 简化：按 1,2,3,5,8,12,18,25 秒累计拍
t=0
for gap in (1,1,1,2,3,4,6,7):
    time.sleep(gap); t+=gap
    m.shot('r7_s%02d' % t)
print('DONE')
