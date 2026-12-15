#!/usr/bin/env python3
"""决定性实验：倒计时自动进救援 → info → boot → 长等待观察"""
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
    print('shot', name, flush=True)

# 不按键，让 10 秒倒计时自动进救援（t~13s 就位）
time.sleep(12)
shot('r_info_pre')
m.type('info', delay=0.15)      # 救援台：失败原因
time.sleep(3)
shot('r_info')
# 强启正常内核
m.type('boot', delay=0.15)
for i, wait in enumerate([8, 8, 10, 15, 20]):
    time.sleep(wait)
    shot('r_boot_%d' % i)
print('--- exceptions in qdbg ---')
os.system("grep -v 'Servicing hardware' /tmp/qdbg.log 2>/dev/null | tail -30 || echo NOLOG")
print('DONE')
