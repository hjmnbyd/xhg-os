#!/usr/bin/env python3
"""v1.61 KASLR 回归：一次开机跑完命令组，逐项截屏。
用法：先手动启动 QEMU（telnet 4444），等 14 秒后运行本脚本。
"""
import sys, time
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

m = Mon()

def step(name, cmd, wait=1.5):
    m.type(cmd, delay=0.05)
    time.sleep(wait)
    m.shot('r161_' + name)
    print('done:', name)

# 进 shell（桌面 → esc）
m.cmd('sendkey esc')
time.sleep(1.5)

step('help',    'help')
step('echo',    'echo hello-kaslr-v161')
step('uptime',  'uptime')
step('mem',     'mem')
step('ls',      'ls')
step('write',   'write test161.txt hello-from-v161')
step('read',    'read test161.txt')
step('del',     'del test161.txt')
step('tasks',   'tasks')
step('whoami',  'whoami')
step('run3',    'run3', wait=3)
step('linux',   'linux', wait=3)
step('linux2',  'linux2', wait=4)
step('art1',    'art1', wait=2)
step('desktop', 'desktop', wait=2)
print('ALL DONE')
