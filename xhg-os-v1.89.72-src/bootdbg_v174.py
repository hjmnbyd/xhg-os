#!/usr/bin/env python3
"""抓 v1.74 普通引导崩溃现场：-d int,cpu_reset + 强制正常启动"""
import subprocess, time, sys, os
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

OUT = '/root/workspace/projects/2977790/.tmp/v174r'
os.makedirs(OUT, exist_ok=True)
subprocess.run(['pkill', '-f', 'qemu-system-x86_64']); time.sleep(2)
if os.path.exists('/tmp/qdbg.log'): os.remove('/tmp/qdbg.log')
qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 128M -smp 2 '
        '-icount shift=10,sleep=on -d int,cpu_reset -D /tmp/qdbg.log '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_dbg.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd='/root/workspace/projects/2977790/os')
time.sleep(5)
m = Mon(); time.sleep(1)

def shot(name):
    m.cmd('screendump %s/%s.ppm' % (OUT, name)); time.sleep(0.6)

shot('dbg_t6')          # t=6s：账本状态画面
m.cmd('sendkey n')      # 强制正常启动
time.sleep(25)
shot('dbg_t32')         # t=32s：正常引导走到哪了
print('--- qdbg tail ---')
os.system('tail -40 /tmp/qdbg.log 2>/dev/null || echo NO LOG')
print('DONE')
