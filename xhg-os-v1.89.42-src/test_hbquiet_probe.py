#!/usr/bin/env python3
"""决定性实验：读内核 hb_quiet(0x4079120) 的运行时值。
boot 后读一次（应 0），links -g 进图形后再读一次（修复生效应 1）。"""
import subprocess, time, sys
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

subprocess.run("pkill -f '^/usr/bin/qemu-system'", shell=True)
time.sleep(2)
qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 128M -smp 2 '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-netdev user,id=n0 -device e1000,netdev=n0,romfile= '
        '-display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_hbq.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd='/root/workspace/projects/2977790/os')
time.sleep(5)
m = Mon()
time.sleep(40)

def dump(tag):
    r = m.cmd('pmemsave 0x4079120 4 /tmp/hbq_%s.bin' % tag)
    time.sleep(1)

def read_val(tag):
    try:
        with open('/tmp/hbq_%s.bin' % tag, 'rb') as f:
            return int.from_bytes(f.read(4), 'little')
    except Exception as e:
        return 'ERR %r' % e

dump('boot')
print('boot hb_quiet =', read_val('boot'))
m.shot('hbq_prompt')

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
time.sleep(35)
dump('links')
print('links hb_quiet =', read_val('links'))
m.shot('hbq_links')
time.sleep(10)
dump('links2')
print('links2 hb_quiet =', read_val('links2'))
m.shot('hbq_links2')
m.cmd('quit')
time.sleep(2)
print('DONE')
