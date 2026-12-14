#!/usr/bin/env python3
"""v1.60 全量回归（KPTI 后首跑）：裸linux + linux2~14 + run3 + echo hello_sig + tls13 自测
linux13 交互三段一次喂完：密码 abc123 + q 退出 raw 段 + Ctrl+C 收尾（v1.48 教训）"""
import sys, time
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

TMP = '/root/workspace/projects/2977790/.tmp'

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

# 1. 裸 linux
m.type('linux', delay=0.14); time.sleep(8); shot('v160r_linux')

# 2-12. linux2~linux6, linux8, linux10~linux12
for c, w in [('linux2',8),('linux3',10),('linux4',12),('linux5',8),
             ('linux6',8),('linux8',10),('linux10',10),('linux11',10),
             ('linux12',10)]:
    m.type(c, delay=0.14); time.sleep(w); shot('v160r_' + c)

# 13. linux13 交互三段：密码 abc123 → q 退出 raw 段 → Ctrl+C 收尾
m.type('linux13', delay=0.14); time.sleep(3)
m.type('abc123', delay=0.14); time.sleep(2)
m.type('q', delay=0.14); time.sleep(8)
m.cmd('sendkey ctrl-c'); time.sleep(4)
shot('v160r_linux13')

# 14. linux14 dlopen 五段
m.type('linux14', delay=0.14); time.sleep(25); shot('v160r_linux14')

# 15-17. run3 / echo hello_sig / tls13 自测
for c, w in [('run3',8),('echo hello_sig',5),('tls13',15)]:
    m.type(c, delay=0.14); time.sleep(w); shot('v160r_' + c.replace(' ','_'))

print('==== red counts ====')
names = ['v160r_linux','v160r_linux2','v160r_linux3','v160r_linux4',
         'v160r_linux5','v160r_linux6','v160r_linux8','v160r_linux10',
         'v160r_linux11','v160r_linux12','v160r_linux13','v160r_linux14',
         'v160r_run3','v160r_echo_hello_sig','v160r_tls13']
bad = 0
for name in names:
    rc = red_count(f'{TMP}/{name}.ppm')
    flag = '' if rc == 0 else '  <-- CHECK'
    if rc != 0: bad += 1
    print(name, 'red=', rc, flag)
print('==== bad:', bad)
