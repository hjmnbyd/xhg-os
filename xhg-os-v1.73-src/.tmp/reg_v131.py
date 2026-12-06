#!/usr/bin/env python3
"""v1.31 全量回归：linux2/3/4/5/6/8/10/11、run3、echo（linux7 网络另测）"""
import sys, time, os
sys.path.insert(0, '/root/workspace/projects/2977790/os/.tmp')
from telmon import Mon

TMP = '/root/workspace/projects/2977790/.tmp'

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

cases = [
    ('linux2', 8), ('linux3', 10), ('linux4', 12), ('linux5', 8),
    ('linux6', 8), ('linux8', 10), ('linux10', 10), ('linux11', 10),
    ('run3', 8), ('echo hello_sig', 5),
]
results = []
for cmd, wait in cases:
    m.type(cmd, delay=0.14)
    time.sleep(wait)
    name = 'reg32_' + cmd.replace(' ', '_').replace('/', '_')
    m.shot(name)
    time.sleep(1)
    results.append((cmd, name))

for cmd, name in results:
    print(cmd, 'red=', red_count(f'{TMP}/{name}.ppm'))
