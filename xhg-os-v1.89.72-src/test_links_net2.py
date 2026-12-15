#!/usr/bin/env python3
"""山⑤真网页测试 v2：冷启动（绕开救援 boot 路径）+ e1000 slirp → 宿主 http.server。
诊断已证 e1000 冷启动正常；本测走桌面终端点开 links。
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
            '<p>timestamp v2-mark-0849</p></body></html>')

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
        '> /tmp/qemu_lgnet2.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd='/root/workspace/projects/2977790/os')
time.sleep(5)
m = Mon()
time.sleep(40)                      # 冷启动到桌面（诊断实测 45s 内到）
m.shot('nw_desktop')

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

# 点终端图标 (48,123)
home(); step(48, 123); time.sleep(0.3); click()
time.sleep(1.0)
m.shot('nw_term')
m.type('links -g http://10.0.2.2:8000/', delay=0.12)
time.sleep(25)                      # 连接+拉取+渲染
m.shot('nw_run1')
time.sleep(15)
m.shot('nw_run2')
m.cmd('quit')
time.sleep(2)
subprocess.run("pkill -f 'http.server 8000'", shell=True)
print('NET2 DONE')
