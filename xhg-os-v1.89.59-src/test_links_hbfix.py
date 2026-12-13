#!/usr/bin/env python3
"""决定性实验：宿主裸 TCP 记录器（记录每次 accept 和原始字节）+ links 图形版。
- TCP 连接到达但无数据 → links 的 write 路径问题
- 连接都没有 → links 的 connect 从未到达内核 tcp_connect
"""
import subprocess, time, sys, os, socket, threading
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

TMP = '/root/workspace/29d6d5b8-831e-4168-9015-ef2991d84c44/.tmp'
LOG = []

def tcp_logger():
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(('0.0.0.0', 8000))
    srv.listen(4)
    srv.settimeout(1.0)
    end = time.time() + 150
    while time.time() < end:
        try:
            c, a = srv.accept()
        except socket.timeout:
            continue
        LOG.append('CONN from %s at %d' % (a, time.time()))
        c.settimeout(2.0)
        try:
            data = c.recv(4096)
            LOG.append('DATA %d bytes: %r' % (len(data), data[:120]))
            c.sendall(b'HTTP/1.0 200 OK\r\nContent-Type: text/html\r\n\r\n'
                      b'<html><body bgcolor=#204080 text=#ffffff><h1>XHG OS net test</h1>'
                      b'<p>fetched by links over slirp</p><p>v4-mark</p></body></html>')
            time.sleep(1)
        except Exception as e:
            LOG.append('ERR %r' % e)
        c.close()
    srv.close()

subprocess.run("pkill -f '^/usr/bin/qemu-system'", shell=True)
subprocess.run("pkill -f 'http.server 8000'", shell=True)
time.sleep(2)
t = threading.Thread(target=tcp_logger, daemon=True)
t.start()
qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 128M -smp 2 '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-netdev user,id=n0 -device e1000,netdev=n0,romfile= '
        '-display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_lgnet4.log 2>&1 &')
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
m.type('links -g http://10.0.2.2:8000/', delay=0.3)
time.sleep(30)
m.shot('hbfix_run1')
time.sleep(30)
m.shot('hbfix_run2')
time.sleep(90)
m.shot('hbfix_run3')
m.cmd('quit')
time.sleep(2)
with open('/tmp/tcplog.txt', 'w') as f:
    f.write('\n'.join(LOG) if LOG else '(no connections at all)')
print('V4 DONE')
