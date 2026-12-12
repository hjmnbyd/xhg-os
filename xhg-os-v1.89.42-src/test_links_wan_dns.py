#!/usr/bin/env python3
"""山⑤续：links 域名抓页——getaddrinfo shim → 内核 500 号后门 DNS。
复用 test_links_wan.py 配方，URL 换成域名（非 IP）。"""
import subprocess, time, sys
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

import os
URL = os.environ.get('TURL','http://neverssl.com/')

subprocess.run("pkill -f '^/usr/bin/qemu-system'", shell=True)
time.sleep(2)
qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 128M -smp 2 '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-netdev user,id=n0 -device e1000,netdev=n0,romfile= '
        '-display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_wan.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd='/root/workspace/projects/2977790/os')
time.sleep(5)
m = Mon()
time.sleep(40)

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
m.type('links -g %s' % URL, delay=0.3)
time.sleep(40)          # DNS + TCP + HTTP 全公网路径
m.shot('wan_dns_run1')
time.sleep(30)
m.shot('wan_dns_run2')
m.cmd('quit')
time.sleep(2)
print('WAN DNS DONE')
