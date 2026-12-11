#!/usr/bin/env python3
"""探针 v2：先 type kaslr 拿物理基址（截图人工读），再按
hb_quiet_phys = P + 0x79120 用 xp 读，links 前后各一次。"""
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
        '> /tmp/qemu_hbq6.log 2>&1 &')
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

def click():
    m.cmd('mouse_button 1'); time.sleep(0.12)
    m.cmd('mouse_button 0'); time.sleep(0.35)

for _ in range(6):
    m.cmd('mouse_move -300 -300'); time.sleep(0.03)
time.sleep(0.3)
step(48, 123); time.sleep(0.3); click()
time.sleep(1.0)
m.type('kaslr', delay=0.3)
time.sleep(2)
m.shot('hbq2_kaslr')

def xp(addr):
    m.f.write(b'xp /1wx 0x%x\n' % addr)
    time.sleep(1.5)
    try:
        out = m.f.read(65536)
    except Exception:
        out = b''
    txt = re.sub(rb'\x1b\[[KD]', b'', out).decode(errors='replace').replace('\x1b[K', '')
    mm = re.findall(r'0*%x:\s*0x([0-9a-fA-F]+)' % addr, txt)
    return mm[-1] if mm else 'FAIL'

# 基址先占位：由外部传入（argv[1]，十六进制物理基址），没有就只截图退出
if len(sys.argv) > 1:
    P = int(sys.argv[1], 16)
    hbq = P + 0x79120
    print('hbq phys = 0x%x, boot val =' % hbq, xp(hbq))
    m.type('links -g http://10.0.2.2:8000/', delay=0.3)
    for i, wait in enumerate([15, 20]):
        time.sleep(wait)
        m.shot('hbq2_l%d' % i)
        print('t%d val =' % i, xp(hbq))
m.cmd('quit')
time.sleep(2)
print('DONE')
