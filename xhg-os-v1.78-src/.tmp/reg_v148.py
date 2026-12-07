#!/usr/bin/env python3
"""v1.48 全量回归：裸linux + linux2/3/4/5/6/8/10/11/12/13/14 + run3 + echo hello_sig + tls13 自测"""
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

def shot(name):
    m.shot(name)
    time.sleep(1)

results = []

# 1. 裸 linux（v1.47 修复的主进程登记路径）
m.type('linux', delay=0.14); time.sleep(8); shot('v148r_linux')
results.append('linux')

# 2-12. linux2~linux6, linux8, linux10~linux12
for c, w in [('linux2',8),('linux3',10),('linux4',12),('linux5',8),
             ('linux6',8),('linux8',10),('linux10',10),('linux11',10),
             ('linux12',10)]:
    m.type(c, delay=0.14); time.sleep(w); shot('v148r_' + c)
    results.append(c)

# 13. linux13 交互三段：喂密码 abc123，再喂 q 退出 raw 段
m.type('linux13', delay=0.14); time.sleep(3)
m.type('abc123', delay=0.14); time.sleep(2)
m.type('q', delay=0.14); time.sleep(8); shot('v148r_linux13')
results.append('linux13')

# 14. linux14 dlopen 五段（ld.so 链接 libc，给足 25s）
m.type('linux14', delay=0.14); time.sleep(25); shot('v148r_linux14')
results.append('linux14')

# 15-16. run3 / echo hello_sig
for c, w in [('run3',8),('echo hello_sig',5)]:
    m.type(c, delay=0.14); time.sleep(w); shot('v148r_' + c.replace(' ','_'))
    results.append(c)

# 17. tls13 内核自测
m.type('tls13', delay=0.14); time.sleep(15); shot('v148r_tls13')
results.append('tls13')

print('==== red counts ====')
for name in ['v148r_linux','v148r_linux2','v148r_linux3','v148r_linux4',
             'v148r_linux5','v148r_linux6','v148r_linux8','v148r_linux10',
             'v148r_linux11','v148r_linux12','v148r_linux13','v148r_linux14',
             'v148r_run3','v148r_echo_hello_sig','v148r_tls13']:
    print(name, 'red=', red_count(f'{TMP}/{name}.ppm'))
