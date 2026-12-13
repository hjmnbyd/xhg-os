#!/usr/bin/env python3
"""v1.68 e1000 DMA 修复后的 linuxserv 专项测试（单次调用内完成）。
流程：起 QEMU(hostfwd 12345→1234, telnet 监视器) → boot 30s → esc 进 shell
→ net 看 DHCP → linuxserv → 沙箱当客人 → 截图。
"""
import subprocess, time, sys, os, socket

sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

OS = '/root/workspace/projects/2977790/os'
LOG = '/root/workspace/.tmp/v168-test'
os.makedirs(LOG, exist_ok=True)
logf = open(LOG + '/serv.log', 'w', buffering=1)

def say(msg):
    logf.write('[%s] %s\n' % (time.strftime('%H:%M:%S'), msg))

subprocess.run(['pkill', '-f', 'qemu-system-x86_64'])
time.sleep(2)
qcmd = ('qemu-system-x86_64 -cpu core2duo -m 32M '
        '-netdev user,id=n0,hostfwd=tcp:127.0.0.1:12345-:1234 '
        '-device e1000,netdev=n0,romfile= '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-display none -monitor telnet:127.0.0.1:18093,server,nowait '
        '> /tmp/qemu_v168serv.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
say('qemu launched, waiting 30s for boot')
time.sleep(30)

m = Mon()
m.cmd('sendkey esc')
time.sleep(2)

def step(name, cmd, wait=2.0):
    m.type(cmd, delay=0.06)
    time.sleep(wait)
    m.shot('serv_' + name)
    say('step done: ' + name)

step('net', 'net', wait=3)          # DHCP 自动领取结果
step('serv', 'linuxserv', wait=2)   # 服务器进 poll 等客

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
m.shot('serv_done')
say('ALL DONE: ' + client_log)
logf.close()
print('RESULT:', client_log)
