#!/usr/bin/env python3
"""v1.48 回归补跑：Ctrl+C 收尾 linux13[3]，重跑 linux14/run3/echo/tls13"""
import sys, time
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

TMP = '/root/workspace/29d6d5b8-831e-4168-9015-ef2991d84c44/.tmp'
m = Mon()
time.sleep(2)

def red_count(p):
    with open(p, 'rb') as f:
        data = f.read()
    parts = data.split(b'\n', 3)
    if len(parts) < 4 or not parts[0].startswith(b'P6'):
        return -1
    px = parts[3] if parts[2].isdigit() else parts[2]
    return sum(1 for i in range(0, len(px) - 2, 3)
               if px[i] > 180 and px[i+1] < 90 and px[i+2] < 90)

# 1) Ctrl+C：linux13 [3] SIGINT 演示收尾
m.cmd('sendkey ctrl-c'); time.sleep(4)
m.shot('v148r2_linux13c'); time.sleep(1)

# 2) 重跑 linux14 / run3 / echo hello_sig / tls13
for c, w, n in [('linux14',25,'v148r2_linux14'),
                ('run3',8,'v148r2_run3'),
                ('echo hello_sig',5,'v148r2_echo_hello_sig'),
                ('tls13',15,'v148r2_tls13')]:
    m.type(c, delay=0.14); time.sleep(w); m.shot(n); time.sleep(1)

for n in ['v148r2_linux13c','v148r2_linux14','v148r2_run3',
          'v148r2_echo_hello_sig','v148r2_tls13']:
    print(n, 'red=', red_count(f'{TMP}/{n}.ppm'))
