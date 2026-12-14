#!/usr/bin/env python3
import subprocess, time, sys
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon
subprocess.run(['pkill','-f','qemu-system-x86_64']); time.sleep(2)
qcmd=('/root/workspace/qemu-offline.sh -cpu core2duo -m 128M -smp 2 '
      '-drive format=raw,file=boot/floppy.img '
      '-drive format=raw,file=boot/disk2.img '
      '-display none -monitor unix:/tmp/qmon2,server,nowait '
      '> /tmp/qemu_v173.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd='/root/workspace/projects/2977790/os')
time.sleep(5)
m=Mon()
time.sleep(1)
m.cmd('sendkey n'); time.sleep(30)
m.cmd('sendkey ret'); time.sleep(3)   # 冲掉卡在键盘队列里的 'n'
m.shot('v173_boot')
def step(name, cmd, wait=2.0):
    time.sleep(1.5)
    m.type(cmd, delay=0.12); time.sleep(wait); m.shot('v173_'+name)
step('v173','linux17',wait=8)
step('tfd','linuxtfd',wait=6)
step('evt','linuxevt',wait=6)
print('DONE')
