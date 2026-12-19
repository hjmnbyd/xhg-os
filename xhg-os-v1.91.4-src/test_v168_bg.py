#!/usr/bin/env python3
"""v1.68 后台验收：一次开机跑完三个新验收 + 回归，逐项截屏留证。
QEMU 带 hostfwd(12345→1234)，linuxserv 跑的时候沙箱侧当客人敲门。
日志写 /root/workspace/.tmp/v168-test/run.log，截图 .ppm 同目录。
"""
import subprocess, time, sys, os, socket

sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

OS = '/root/workspace/projects/2977790/os'
LOG = '/root/workspace/.tmp/v168-test'
os.makedirs(LOG, exist_ok=True)
logf = open(LOG + '/run.log', 'w', buffering=1)

def say(msg):
    logf.write('[%s] %s\n' % (time.strftime('%H:%M:%S'), msg))

# ---- 1. 重启 QEMU（带 hostfwd）----
subprocess.run(['pkill', '-f', 'qemu-system-x86_64'])
time.sleep(2)
qcmd = ('qemu-system-x86_64 -cpu core2duo -m 32M '
        '-netdev user,id=n0,hostfwd=tcp:127.0.0.1:12345-:1234 '
        '-device e1000,netdev=n0,romfile= '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_v168.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
say('qemu launched, waiting 30s for boot')
time.sleep(30)

m = Mon()
# 桌面 → esc 进 shell
m.cmd('sendkey esc')
time.sleep(2)

def step(name, cmd, wait=2.0):
    m.type(cmd, delay=0.06)
    time.sleep(wait)
    m.shot('v168_' + name)
    say('step done: ' + name)

# ---- 2. 两个自足验收 ----
step('poll',  'linuxpoll', wait=3)
step('evt',   'linuxevt',  wait=4)

# ---- 3. linuxserv：先起服务器，沙箱当客人 ----
m.type('linuxserv', delay=0.06)
time.sleep(2)                       # 服务器进 poll 等客
say('serv listening, client connecting')
client_log = ''
try:
    s = socket.create_connection(('127.0.0.1', 12345), timeout=8)
    time.sleep(1)
    s.sendall(b'hello serv')
    time.sleep(1)
    r1 = s.recv(100)
    s.sendall(b'bye')
    time.sleep(1)
    r2 = s.recv(100)
    s.close()
    client_log = 'echo1=%r echo2=%r' % (r1, r2)
except Exception as e:
    client_log = 'CLIENT FAIL: %r' % (e,)
say('client result: ' + client_log)
time.sleep(3)
m.shot('v168_serv')
say('serv screenshot taken')

# ---- 4. 回归 ----
step('reg_pt',   'linuxpt', wait=4)
step('reg_ep',   'linuxep', wait=3)
step('reg_linux','linux',   wait=3)
step('reg_linux2','linux2', wait=4)
step('reg_run3', 'run3',    wait=3)
step('reg_ls',   'ls',      wait=1.5)
step('reg_pipe', 'ls | count', wait=2)
# 重定向：> 走 shift-dot
for ch in 'echo v168ok > /t168.txt':
    k = 'shift-dot' if ch == '>' else ('spc' if ch == ' ' else ch)
    m.cmd('sendkey ' + k)
    time.sleep(0.06)
m.cmd('sendkey ret')
time.sleep(1.5)
m.shot('v168_reg_redirect')
step('reg_read', 'read /t168.txt', wait=1.5)
step('reg_del',  'del /t168.txt', wait=1.5)

say('ALL DONE')
logf.close()
