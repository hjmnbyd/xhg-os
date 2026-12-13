#!/usr/bin/env python3
"""v1.31 termios 实测：linux13 三段演示 + 红字检测"""
import sys, time, subprocess, os
sys.path.insert(0, '/root/workspace/projects/2977790/os/.tmp')
from telmon import Mon

TMP = '/root/workspace/projects/2977790/.tmp'
os.makedirs(TMP, exist_ok=True)

m = Mon()
time.sleep(2)
m.shot('t31_boot')
time.sleep(3)

m.type('linux13', delay=0.15)
time.sleep(3)
m.shot('t31_s1_prompt')      # 应显示 [1] password (echo off) 提示

# ① 密码：打 abc123 回车——屏幕上不应出现 abc123
for ch in 'abc123':
    m.cmd('sendkey ' + ch)
    time.sleep(0.15)
m.cmd('sendkey ret')
time.sleep(2)
m.shot('t31_s1_out')         # 应显示 got 6 chars: ******

# ② 逐字符：打 x y q（无回车）——每个字符即时出现
for ch in 'xyq':
    m.cmd('sendkey ' + ch)
    time.sleep(0.2)
time.sleep(2)
m.shot('t31_s2_out')         # 应显示 xy（q 不回显由程序控制）+ typed N chars

# ③ 真实 Ctrl+C：handler 应接住
m.cmd('sendkey ctrl-c')
time.sleep(3)
m.shot('t31_s3_out')         # 应显示 caught SIGINT + termios works!

# 回 shell 心跳确认
m.type('echo t31_done', delay=0.12)
time.sleep(2)
m.shot('t31_shell')

def red_count(p):
    with open(p, 'rb') as f:
        data = f.read()
    parts = data.split(b'\n', 3)
    if len(parts) < 4 or not parts[0].startswith(b'P6'):
        return -1
    px = parts[3] if parts[2].isdigit() else parts[2]
    return sum(1 for i in range(0, len(px) - 2, 3)
               if px[i] > 180 and px[i+1] < 90 and px[i+2] < 90)

for n in ['t31_s1_prompt', 't31_s1_out', 't31_s2_out', 't31_s3_out', 't31_shell']:
    print(n, 'red=', red_count(f'{TMP}/{n}.ppm'))
