#!/usr/bin/env python3
"""v1.59 桌面验收（自定位版）：先甩到左上角归零，再绝对定位"""
import sys, time
sys.path.insert(0, '.')
from qmon import Mon

TMP = '/root/workspace/29d6d5b8-831e-4168-9015-ef2991d84c44/.tmp'

m = Mon()
time.sleep(0.5)

def step(dx, dy):
    """分步发送相对位移，每步 ≤60"""
    while dx or dy:
        sx = max(-60, min(60, dx)); dx -= sx
        sy = max(-60, min(60, dy)); dy -= sy
        m.cmd(f'mouse_move {sx} {sy}')
        time.sleep(0.03)

def home():
    """甩到左上角，靠内核 clamp 归零，光标必在 (0,0)"""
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

# 1. 开始按钮 (22,528) → 菜单
go(22, 528)
shot('t1_cursor_at_start')
click()
time.sleep(0.4)
shot('t2_menu_open')

# 2. 「壁纸」项 (50,495)
go(50, 495)
shot('t3_wp_hover')
click()
time.sleep(0.4)
shot('t4_wp_submenu')

# 3. 「壁纸 1」(170,514) → 初音演唱会
go(170, 514)
click()
time.sleep(1.2)
shot('t5_wallpaper1')

# 4. 开始 → 任务管理器 (50,463)
go(22, 528)
click()
time.sleep(0.4)
go(50, 463)
click()
time.sleep(0.8)
shot('t6_taskmgr')

m.s.close()
print('done')
