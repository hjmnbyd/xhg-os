#!/usr/bin/env python3
"""v1.9 拼音输入实测：开关、选字、混排、关掉"""
import sys, time
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

m = Mon()
KEYMAP = {' ': 'spc'}

def key(ch):
    m.cmd('sendkey ' + KEYMAP.get(ch, ch))
    time.sleep(0.12)

def word(s):          # 打一串键，不打回车
    for ch in s:
        key(ch)

def line(s):          # 打一串键 + 回车
    word(s)
    m.cmd('sendkey ret')
    time.sleep(0.3)

time.sleep(2)
line('lang cn')                 # 中文界面
line('py')                      # 开输入法
m.shot('ime_on')
# 测 1：echo 后拼「你好」
word('echo ')
word('ni'); key(' '); key('1')  # ni -> 候选 -> 选「你」
word('hao'); key(' '); key('1') # hao -> 候选 -> 选「好」
m.shot('ime_typing')
m.cmd('sendkey ret'); time.sleep(0.4)
m.shot('ime_echo')
# 测 2：write 文件用中文
word('write hi ')
word('mi'); key(' '); key('1')  # 迷
word('ni'); key(' '); key('1')  # 你
m.cmd('sendkey ret'); time.sleep(0.4)
m.shot('ime_write')
line('read hi')
m.shot('ime_read')
# 测 3：没拼完直接回车（字母原样上交）+ 关输入法
line('py')
line('echo pinyin off now')
m.shot('ime_off')
m.s.close()
