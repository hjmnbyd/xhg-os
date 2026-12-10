#!/usr/bin/env python3
"""v1.30 信号补全实测：linux12 演示 + 红字检测"""
import sys, time, subprocess, os
sys.path.insert(0, '/root/workspace/projects/2977790/os/.tmp')
from telmon import Mon

TMP = '/root/workspace/projects/2977790/.tmp'
os.makedirs(TMP, exist_ok=True)

m = Mon()
time.sleep(2)
m.shot('sig_boot')
time.sleep(3)
m.shot('sig_ready')

m.type('linux12', delay=0.15)
time.sleep(6)
m.shot('sig_out1')
time.sleep(4)
m.shot('sig_out2')

# 回 shell 心跳确认
m.type('echo sig_done', delay=0.12)
time.sleep(2)
m.shot('sig_shell')

def red_count(p):
    with open(p, 'rb') as f:
        data = f.read()
    parts = data.split(b'\n', 3)
    if len(parts) < 4 or not parts[0].startswith(b'P6'):
        return -1
    px = parts[3] if parts[2].isdigit() else parts[2]
    return sum(1 for i in range(0, len(px) - 2, 3)
               if px[i] > 180 and px[i+1] < 90 and px[i+2] < 90)

for n in ['sig_out1', 'sig_out2', 'sig_shell']:
    print(n, 'red=', red_count(f'{TMP}/{n}.ppm'))
