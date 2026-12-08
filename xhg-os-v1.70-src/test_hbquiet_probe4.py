#!/usr/bin/env python3
"""探针 v3：xp 物理 0x5810 拿 KASLR 基址 P，hb_quiet 物理址 = P + 0x79120。
links 进图形前后各读一次。"""
import subprocess, time, sys, os, re
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

subprocess.run("pkill -f '^/usr/bin/qemu-system'", shell=True)
time.sleep(2)
qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 128M -smp 2 '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-netdev user,id=n0 -device e1000,netdev=n0,romfile= '
        '-display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_hbq7.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd='/root/workspace/projects/2977790/os')
time.sleep(5)
m = Mon()
time.sleep(40)

def xp_raw(addr):
    m.f.write(b'xp /1wx 0x%x\n' % addr)
    time.sleep(1.5)
    try:
        out = m.f.read(65536)
    except Exception:
        out = b''
    txt = re.sub(rb'\x1b\[[KD]', b'', out).decode(errors='replace').replace('\x1b[K', '')
    mm = re.findall(r'0*%x:\s*0x([0-9a-fA-F]+)' % addr, txt)
    return mm[-1] if mm else 'FAIL'

P = int(xp_raw(0x5810), 16)
print('KASLR base P = 0x%x' % P)
hbq = P + 0x79120
print('hb_quiet phys = 0x%x' % hbq)
print('boot val =', xp_raw(hbq))

def step(dx, dy):
    while dx or dy:
        sx = max(-60, min(60, dx)); dx -= sx
        sy = max(-60, min(60, dy)); dy -= sy
        m.cmd('mouse_move %d %d' % (sx, sy))
        time.sleep(0.03)

def click():
    m.cmd('mouse_button 1'); time.sleep(0.12)
    m.cmd('mouse_button 0'); time.sleep(0.35)

for _ in range(6):
    m.cmd('mouse_move -300 -300'); time.sleep(0.03)
time.sleep(0.3)
step(48, 123); time.sleep(0.3); click()
time.sleep(1.0)
m.type('links -g http://10.0.2.2:8000/', delay=0.3)
for i, wait in enumerate([15, 20]):
    time.sleep(wait)
    m.shot('hbq3_l%d' % i)
    print('t%d val =' % i, xp_raw(hbq))
m.cmd('quit')
time.sleep(2)
print('DONE')
