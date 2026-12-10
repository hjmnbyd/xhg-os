#!/usr/bin/env python3
"""v1.14 回归：各命令 + 晚期运行 linux2。
注意：QEMU monitor 同一时刻只认一个连接，整个会话必须复用同一个 Mon。
"""
import subprocess, time, sys
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

TMP = '/root/workspace/29d6d5b8-831e-4168-9015-ef2991d84c44/.tmp'
OS = '/root/workspace/projects/2977790/os'

def boot():
    subprocess.run(['pkill', '-f', 'qemu-system-x86'], capture_output=True)
    time.sleep(0.8)
    p = subprocess.Popen(['qemu-system-x86_64', '-cpu', 'core2duo', '-m', '16M', '-net', 'none',
                          '-display', 'none', '-monitor', 'unix:/tmp/qmon2,server,nowait',
                          '-drive', f'format=raw,file={OS}/boot/floppy.img'],
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(0.6)
    return p

def shot(m, name):
    m.cmd('screendump %s/%s.ppm' % (TMP, name))
    time.sleep(0.6)
    from PIL import Image
    Image.open(f'{TMP}/{name}.ppm').save(f'{TMP}/{name}.png')

# 1) 晚期运行：等 15 秒再跑 linux2
p = boot()
time.sleep(15)
m = Mon()
m.type('linux2', delay=0.05)
time.sleep(3)
shot(m, 'late_linux2')
p.terminate()
m.s.close()
print('late linux2 done')

# 2) run3 + echo + linux
p = boot()
m = Mon()
m.type('run3', delay=0.05)
time.sleep(2)
m.type('echo hello', delay=0.05)
time.sleep(1.5)
m.type('linux', delay=0.05)
time.sleep(2.5)
shot(m, 'mixed_cmds')
p.terminate()
m.s.close()
print('mixed cmds done')
