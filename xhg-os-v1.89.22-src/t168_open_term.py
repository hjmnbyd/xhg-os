#!/usr/bin/env python3
"""v1.68 验收辅助：打开桌面终端窗口并执行一条命令"""
import sys, time
sys.path.insert(0, '.')
from qmon import Mon

TMP = '/root/workspace/29d6d5b8-831e-4168-9015-ef2991d84c44/.tmp'

m = Mon()
time.sleep(0.5)

def step(dx, dy):
    while dx or dy:
        sx = max(-60, min(60, dx)); dx -= sx
        sy = max(-60, min(60, dy)); dy -= sy
        m.cmd(f'mouse_move {sx} {sy}')
        time.sleep(0.03)

def home():
    for _ in range(6):
        m.cmd('mouse_move -300 -300')
        time.sleep(0.03)
    time.sleep(0.3)

def click():
    m.cmd('mouse_button 1'); time.sleep(0.12)
    m.cmd('mouse_button 0'); time.sleep(0.35)

def shot(name):
    m.cmd(f'screendump {TMP}/{name}.ppm'); time.sleep(0.7)

def go(tx, ty):
    home()
    step(tx, ty)
    time.sleep(0.3)

# 打开终端窗口：图标中心约 (48,123)
go(48, 123)
click()
time.sleep(0.8)
shot('t168_term_open')

# 终端窗口打开后光标应在输入框，直接打命令
cmd = sys.argv[1] if len(sys.argv) > 1 else 'ls'
m.type(cmd)
time.sleep(0.5)
shot('t168_after_cmd')

m.s.close()
print('done')
