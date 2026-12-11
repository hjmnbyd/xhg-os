#!/usr/bin/env python3
"""links 文本 dump 模式诊断：错误信息直接打到终端，看卡在哪一步。
对照：linux7 已证内核 TCP 正常 → 差异在 musl/links 的调用路径。
"""
import subprocess, time, sys, os
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

TMP = '/root/workspace/29d6d5b8-831e-4168-9015-ef2991d84c44/.tmp'

WWW = '/tmp/www80'
os.makedirs(WWW, exist_ok=True)
with open(WWW + '/index.html', 'w') as f:
    f.write('<html><body>dump test page</body></html>')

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
        '> /tmp/qemu_ldump.log 2>&1 &')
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
m.type('links -dump http://10.0.2.2:8000/', delay=0.12)
time.sleep(20)
m.shot('ld_dump1')
time.sleep(15)
m.shot('ld_dump2')
m.cmd('quit')
time.sleep(2)
subprocess.run("pkill -f 'http.server 8000'", shell=True)
print('LDUMP DONE')
