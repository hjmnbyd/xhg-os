#!/usr/bin/env python3
import subprocess, time, sys
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon
subprocess.run(['pkill','-f','qemu-system-x86_64']); time.sleep(2)
qcmd=('/root/workspace/qemu-offline.sh -cpu core2duo -m 128M -smp 2 '
      '-drive format=raw,file=boot/floppy.img '
      '-drive format=raw,file=boot/disk2.img '
      '-display none -monitor unix:/tmp/qmon2,server,nowait '
      '> /tmp/qemu_v172r3.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd='/root/workspace/projects/2977790/os')
time.sleep(25)          # 等救援 shell 稳定出现
m=Mon()
m.type('clear', delay=0.06); time.sleep(1.5)   # 清失败计数
m.shot('r3_cleared')
m.type('boot', delay=0.06); time.sleep(25)     # 直接正常启动
m.shot('r3_boot')
def step(name, cmd, wait=2.0):
    m.type(cmd, delay=0.06); time.sleep(wait); m.shot('r3_'+name)
step('sch','linuxsch',wait=12)
step('pt','linuxpt',wait=6)
step('ep','linuxep',wait=4)
step('l4','linux4',wait=6)
step('l1','linux',wait=4)
step('l2','linux2',wait=4)
step('run3','run3',wait=4)
step('poll','linuxpoll',wait=6)
step('evt','linuxevt',wait=6)
step('sys','linuxsys',wait=4)
step('ls','ls',wait=2)
step('pipe','ls|count',wait=2)
step('echo','echo v172ok > t172.txt',wait=2)
step('read','read t172.txt',wait=2)
step('del','del t172.txt',wait=2)
step('del2','read t172.txt',wait=2)
step('m','linuxm',wait=8)
step('l6','linux6',wait=6)
step('l14','linux14',wait=6)
print('ALL DONE')
