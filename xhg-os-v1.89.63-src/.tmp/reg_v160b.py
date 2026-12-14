#!/usr/bin/env python3
"""v1.60 全量回归·防御版：每条命令前先发哑回车（空行），防首字符吞失；
红屏统计改读 qmon 实际截图目录。linux13 密码段不加哑键（会提交空密码）。"""
import sys, time
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

SHOT_TMP = '/root/workspace/29d6d5b8-831e-4168-9015-ef2991d84c44/.tmp'

m = Mon(unix='/tmp/qmon2')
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

def run(text, wait, name, dummy=True):
    if dummy:
        m.cmd('sendkey ret')   # 哑回车：若首键被吞，吞的是这个空行
        time.sleep(1)
    m.type(text, delay=0.14)
    time.sleep(wait)
    shot(name)

names = []
# 1. 裸 linux
run('linux', 8, 'v160b_linux'); names.append('v160b_linux')
# 2-12. linux2~linux6, linux8, linux10~linux12
for c, w in [('linux2',8),('linux3',10),('linux4',12),('linux5',8),
             ('linux6',8),('linux8',10),('linux10',10),('linux11',10),
             ('linux12',10)]:
    run(c, w, 'v160b_' + c); names.append('v160b_' + c)
# 13. linux13 交互三段：密码 abc123 → q 退出 raw 段 → Ctrl+C 收尾（无哑键）
m.type('linux13', delay=0.14); time.sleep(3)
m.type('abc123', delay=0.14); time.sleep(2)
m.type('q', delay=0.14); time.sleep(8)
m.cmd('sendkey ctrl-c'); time.sleep(4)
shot('v160b_linux13'); names.append('v160b_linux13')
# 14. linux14 dlopen 五段
run('linux14', 25, 'v160b_linux14'); names.append('v160b_linux14')
# 15-17. run3 / echo hello_sig / tls13
run('run3', 8, 'v160b_run3'); names.append('v160b_run3')
run('echo hello_sig', 5, 'v160b_echo_hello_sig'); names.append('v160b_echo_hello_sig')
run('tls13', 15, 'v160b_tls13'); names.append('v160b_tls13')

print('==== red counts ====')
bad = 0
for name in names:
    rc = red_count(f'{SHOT_TMP}/{name}.ppm')
    flag = '' if rc == 0 else '  <-- CHECK'
    if rc != 0: bad += 1
    print(name, 'red=', rc, flag)
print('==== bad:', bad)
