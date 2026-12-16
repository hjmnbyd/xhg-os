#!/usr/bin/env python3
"""v1.74 wait4 回归复现 v2：gdemo → memtest → bench → linuxsch 单会话。
每步校验 QEMU 存活 + screendump 产物，失败即报。"""
import subprocess, time, sys, os
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

OUT = '/root/workspace/projects/2977790/.tmp/v174r'
os.makedirs(OUT, exist_ok=True)
for f in os.listdir(OUT):
    os.remove(os.path.join(OUT, f))

subprocess.run(['pkill', '-f', 'qemu-system-x86_64']); time.sleep(2)
qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 128M -smp 2 '
        '-icount shift=10,sleep=on '
        '-netdev user,id=n0 -device e1000,netdev=n0,romfile= '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_schr.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd='/root/workspace/projects/2977790/os')
time.sleep(5)

def qemu_alive():
    r = subprocess.run(['pgrep', '-f', 'qemu-system-x86_64'],
                       capture_output=True, text=True)
    return r.returncode == 0

assert qemu_alive(), 'QEMU died immediately, log:\n' + open('/tmp/qemu_schr.log').read()
m = Mon()
time.sleep(1)

def shot(name):
    m.cmd('screendump %s/%s.ppm' % (OUT, name))
    time.sleep(0.6)
    p = os.path.join(OUT, name + '.ppm')
    assert os.path.exists(p), 'screendump failed: ' + name
    return p

shot('boot')
m.cmd('sendkey n'); time.sleep(30)
m.cmd('sendkey ret'); time.sleep(3)
shot('boot2')
assert qemu_alive(), 'QEMU died during boot'

def step(name, cmd, wait=2.0):
    time.sleep(1.2)
    m.type(cmd, delay=0.12); time.sleep(wait)
    shot(name)
    assert qemu_alive(), 'QEMU died at ' + name
    print(name, 'ok', flush=True)

step('gdemo', 'gdemo', wait=25)
step('memtest', 'memtest', wait=20)
step('bench', 'bench', wait=70)
step('sch', 'linuxsch', wait=15)
print('ALL DONE')
