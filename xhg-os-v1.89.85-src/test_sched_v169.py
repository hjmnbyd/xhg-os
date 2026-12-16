#!/usr/bin/env python3
"""v1.69 完整调度器验收（单次调用内完成）。
linuxsch（wait4 阻塞收尸 + futex 点名唤醒）+ 全套回归。
监视器走 unix /tmp/qmon2。"""
import subprocess, time, sys, os

sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

OS = '/root/workspace/projects/2977790/os'
LOG = '/root/workspace/projects/2977790/.tmp'
os.makedirs(LOG, exist_ok=True)
logf = open(LOG + '/v169.log', 'w', buffering=1)

def say(msg):
    logf.write('[%s] %s\n' % (time.strftime('%H:%M:%S'), msg))

subprocess.run(['pkill', '-f', 'qemu-system-x86_64'])
time.sleep(2)
qcmd = ('/root/workspace/qemu-offline.sh -cpu core2duo -m 32M -smp 2 '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_v169.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
say('qemu launched, waiting 30s for boot')
time.sleep(30)

m = Mon()
m.cmd('sendkey esc')
time.sleep(2)

def step(name, cmd, wait=2.0):
    m.type(cmd, delay=0.06)
    time.sleep(wait)
    m.shot('v169_' + name)
    say('step done: ' + name)

# 新验收：wait4 真阻塞（子睡1s）+ futex 点名（再1s），给足 12s
step('sch', 'linuxsch', wait=12)
# 回归
step('pt', 'linuxpt', wait=6)
step('ep', 'linuxep', wait=4)
step('l4', 'linux4', wait=6)
step('l1', 'linux', wait=4)
step('l2', 'linux2', wait=4)
step('run3', 'run3', wait=4)
step('poll', 'linuxpoll', wait=6)
step('evt', 'linuxevt', wait=6)
step('ls', 'ls', wait=2)
step('pipe', 'ls|count', wait=2)
step('echo', 'echo v169ok > t169.txt', wait=2)
step('read', 'read t169.txt', wait=2)
step('del', 'del t169.txt', wait=2)
step('del2', 'read t169.txt', wait=2)
say('ALL DONE')
logf.close()
print('ALL DONE')
