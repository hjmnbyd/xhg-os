#!/usr/bin/env python3
"""v1.72 动态 glibc 验收（单次调用内完成）。
用法：v172_test.py A|B
  A：8.12 运行时全量（linuxm/linux6/linux14 + 回归抽样）
  B：8.9 运行时（换库后复跑 linuxm/linux6/linux14）
监视器走 unix /tmp/qmon2。"""
import subprocess, time, sys, os

sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

PHASE = sys.argv[1] if len(sys.argv) > 1 else 'A'
OS = '/root/workspace/projects/2977790/os'
LOG = '/root/workspace/projects/2977790/.tmp'
os.makedirs(LOG, exist_ok=True)
logf = open(LOG + '/v172_%s.log' % PHASE, 'w', buffering=1)

def say(msg):
    logf.write('[%s] %s\n' % (time.strftime('%H:%M:%S'), msg))

subprocess.run(['pkill', '-f', 'qemu-system-x86_64'])
time.sleep(2)
qcmd = ('/root/workspace/qemu-offline.sh -cpu core2duo -m 128M -smp 2 '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_v172.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
say('qemu launched, waiting 30s for boot')
time.sleep(30)

m = Mon()
m.cmd('sendkey esc')
time.sleep(2)

def step(name, cmd, wait=2.0):
    m.type(cmd, delay=0.06)
    time.sleep(wait)
    m.shot('v172_%s_%s' % (PHASE, name))
    say('step done: ' + name)

if PHASE == 'A':
    step('math', 'linuxm', wait=6)
    step('dyn', 'linux6', wait=5)
    step('dlopen', 'linux14', wait=5)
    step('pt', 'linuxpt', wait=6)
    step('l2', 'linux2', wait=4)
    step('run3', 'run3', wait=4)
    step('pipe', 'ls|count', wait=2)
else:
    step('math', 'linuxm', wait=6)
    step('dyn', 'linux6', wait=5)
    step('dlopen', 'linux14', wait=5)

say('ALL DONE PHASE ' + PHASE)
logf.close()
m.s.close()
subprocess.run(['pkill', '-f', 'qemu-system-x86_64'])
print('ALL DONE ' + PHASE)
