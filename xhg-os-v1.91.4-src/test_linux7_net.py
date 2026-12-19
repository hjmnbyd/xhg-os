#!/usr/bin/env python3
"""对照实验：无 icount + e1000 配置下跑 linux7（glibc_net，v1.21 验收过的真上网程序）。
若 linux7 通 → 内核 TCP 没坏，问题在 links/musl 侧；若不通 → 无 icount 配置下网络栈回归。
"""
import subprocess, time, sys, os
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

TMP = '/root/workspace/29d6d5b8-831e-4168-9015-ef2991d84c44/.tmp'

WWW = '/tmp/www80'
os.makedirs(WWW, exist_ok=True)
with open(WWW + '/hello.txt', 'w') as f:
    f.write('hello from host http server\n')

subprocess.run("pkill -f '^/usr/bin/qemu-system'", shell=True)
subprocess.run("pkill -f 'http.server 8000'", shell=True)
time.sleep(2)
subprocess.Popen('cd %s && exec python3 -m http.server 8000 > /tmp/www80.log 2>&1' % WWW, shell=True)
time.sleep(1)
qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 128M -smp 2 '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-netdev user,id=n0 -device e1000,netdev=n0,romfile= '
        '-display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_l7.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd='/root/workspace/projects/2977790/os')
time.sleep(5)
m = Mon()
time.sleep(40)                      # 冷启动到桌面

def step(dx, dy):
    while dx or dy:
        sx = max(-60, min(60, dx)); dx -= sx
        sy = max(-60, min(60, dy)); dy -= sy
        m.cmd('mouse_move %d %d' % (sx, sy))
        time.sleep(0.03)

def home():
    for _ in range(6):
        m.cmd('mouse_move -300 -300')
        time.sleep(0.03)
    time.sleep(0.3)

def click():
    m.cmd('mouse_button 1'); time.sleep(0.12)
    m.cmd('mouse_button 0'); time.sleep(0.35)

home(); step(48, 123); time.sleep(0.3); click()
time.sleep(1.0)
m.type('linux7', delay=0.12)
time.sleep(20)
m.shot('l7_run1')
time.sleep(10)
m.shot('l7_run2')
m.cmd('quit')
time.sleep(2)
subprocess.run("pkill -f 'http.server 8000'", shell=True)
print('L7 DONE')
