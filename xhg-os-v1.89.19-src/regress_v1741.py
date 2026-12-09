#!/usr/bin/env python3
"""v1.74.1 全套回归：无 icount（对齐 v1.73 配方），跑完验证镜像完整性"""
import subprocess, time, sys
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon
subprocess.run("pkill -f '^/usr/bin/qemu-system'", shell=True); time.sleep(2)
qcmd=('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 128M -smp 2 '
      '-drive format=raw,file=boot/floppy.img '
      '-drive format=raw,file=boot/disk2.img '
      '-display none -monitor unix:/tmp/qmon2,server,nowait '
      '> /tmp/qemu_v1741r.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd='/root/workspace/projects/2977790/os')
time.sleep(5)
m=Mon()
time.sleep(1)
# fail_count=0：1 秒菜单自动过 → 体检 → 内核 → shell
time.sleep(32)
m.shot('f_boot')
def step(name, cmd, wait=2.0):
    time.sleep(1.5)
    m.type(cmd, delay=0.12); time.sleep(wait); m.shot('f_'+name)
    print('step', name, flush=True)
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
step('echo','echo v1741ok > t1741.txt',wait=2)
step('read','read t1741.txt',wait=2)
step('del','del t1741.txt',wait=2)
step('del2','read t1741.txt',wait=2)
step('tfd','linuxtfd',wait=6)
step('v17','linux17',wait=10)
step('m','linuxm',wait=8)
step('l6','linux6',wait=6)
step('l14','linux14',wait=6)
print('ALL DONE')
