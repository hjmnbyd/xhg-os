#!/usr/bin/env python3
"""v1.32 全量回归：逐命令截图，红字检测
教训修正（v1.32 当晚）：
1. linux13 是交互演示（要输密码、按 q 退出），跑完必须喂完演示再发下一条命令，
   否则后续按键全被 termios 演示吃掉（曾把 'linux14' 当密码吞掉）。
2. shell 没有 reboot_mcat 命令；重启用 QEMU 监视器 system_reset，重启后用 mcat 验证 MFS。
3. keymap 必须含 '_' -> 'underscore'，否则下划线根本打不进去。
"""
import socket, time

TMP = '/root/workspace/projects/2977790/os/.tmp/dl'

class Mon:
    def __init__(self, tcp=('127.0.0.1', 4444)):
        self.s = socket.socket(socket.AF_INET); self.s.connect(tcp)
        self.s.settimeout(0.5); self.f = self.s.makefile('rwb', buffering=0)
        try: self.f.read(65536)
        except Exception: pass
        self.s.settimeout(5)
    def cmd(self, c):
        self.f.write((c+'\n').encode()); time.sleep(0.05)
        try: return self.f.read(65536)
        except Exception: return b''
    def type(self, text, delay=0.1):
        keymap = {' ': 'spc', '.': 'dot', '/': 'slash', '-': 'minus',
                  '=': 'equal', '_': 'underscore'}
        for ch in text:
            k = 'shift-'+ch.lower() if ch.isupper() else keymap.get(ch, ch)
            self.cmd('sendkey '+k); time.sleep(delay)
        self.cmd('sendkey ret'); time.sleep(0.3)
    def shot(self, name):
        self.cmd('screendump %s/%s.ppm' % (TMP, name)); time.sleep(0.7)

CASES = [
    ('run3', 3, 'r3'), ('echo', 2, 'ec'), ('linux2', 8, 'l2'),
    ('linux3', 12, 'l3'),   # 交互程序：会等输名字，跑完自动退出
    ('linux4', 8, 'l4'), ('linux5', 10, 'l5'),
    ('linux6', 8, 'l6'), ('linux8', 8, 'l8'), ('linux10', 8, 'l10'),
    ('linux11', 8, 'l11'), ('linux12', 8, 'l12'),
    ('linux13', 10, 'l13'),
]
m = Mon(); time.sleep(3)  # 等启动完再打字
for cmd, wait, tag in CASES:
    m.type(cmd); time.sleep(wait); m.shot(tag)

# linux13 交互演示收尾：喂密码回车，再按 q 退出 raw mode，回到 shell
for ch in '1234567':
    m.type(ch, delay=0.05)
m.type('q', delay=0.05)
time.sleep(2)

m.type('linux14'); time.sleep(25); m.shot('l14')
m.type('linux5'); time.sleep(12)          # 往 MFS 写 /note.txt
m.cmd('system_reset'); time.sleep(8)      # 监视器真重启
m.type('mcat /note.txt'); time.sleep(2); m.shot('rb')  # 应看到 note 内容
m.s.close()
print('regress shots done')
