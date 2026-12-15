#!/usr/bin/env python3
import subprocess, time, sys
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon
subprocess.run(['pkill','-f','qemu-system-x86_64']); time.sleep(2)
qcmd=('/root/workspace/qemu-offline.sh -cpu core2duo -m 128M -smp 2 '
      '-drive format=raw,file=boot/floppy.img '
      '-drive format=raw,file=boot/disk2.img '
      '-display none -monitor unix:/tmp/qmon2,server,nowait '
      '> /tmp/qemu_v172r5.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd='/root/workspace/projects/2977790/os')
time.sleep(5)
m=Mon()
for i in range(6, 15):
    time.sleep(2)
    m.shot('r5_t%02d' % i)
m.cmd('sendkey n'); time.sleep(3)
m.shot('r5_aftern')
time.sleep(25)
m.shot('r5_boot')
print('DONE')
