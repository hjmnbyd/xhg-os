#!/usr/bin/env python3
"""links 图形版抓网页测试 v3：慢速打字防丢键，回车前截图核对命令行。
背景：dump 测试证实心跳打印会干扰打字（两次丢键），此前 URL 可能被打残。
"""
import subprocess, time, sys, os
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

TMP = '/root/workspace/29d6d5b8-831e-4168-9015-ef2991d84c44/.tmp'

WWW = '/tmp/www80'
os.makedirs(WWW, exist_ok=True)
with open(WWW + '/index.html', 'w') as f:
    f.write('<html><head><title>net ok</title></head><body bgcolor="#204080" text="#ffffff">'
            '<h1>XHG OS net test</h1><p>fetched by links 2.29 over slirp</p>'
            '<p>timestamp v3-mark-0905</p></body></html>')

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
        '> /tmp/qemu_lgnet3.log 2>&1 &')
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
# 慢速打字：每字符 0.3s，打完先核对再回车
m.type('links -g http://10.0.2.2:8000/', delay=0.3)
time.sleep(1.5)
m.shot('v3_typed')          # 回车已随 type 发出，核对命令行回显
time.sleep(30)
m.shot('v3_run1')
time.sleep(30)
m.shot('v3_run2')
m.cmd('quit')
time.sleep(2)
subprocess.run("pkill -f 'http.server 8000'", shell=True)
print('V3 DONE')
