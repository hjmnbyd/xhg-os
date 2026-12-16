#!/usr/bin/env python3
"""v1.32 补测：重启后 MFS 持久化 + 回归环境下的 linux14（修复 keymap 下划线）"""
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
    def type(self, text, delay=0.12):
        keymap = {' ': 'spc', '.': 'dot', '/': 'slash', '-': 'minus',
                  '=': 'equal', '_': 'underscore'}
        for ch in text:
            k = 'shift-'+ch.lower() if ch.isupper() else keymap.get(ch, ch)
            self.cmd('sendkey '+k); time.sleep(delay)
        self.cmd('sendkey ret'); time.sleep(0.3)
    def shot(self, name):
        self.cmd('screendump %s/%s.ppm' % (TMP, name)); time.sleep(0.8)

m = Mon(); time.sleep(3)          # 等启动
m.type('linux3'); time.sleep(10)  # 往 MFS 写 /note.txt
m.type('reboot_mcat'); time.sleep(12)  # 重启
m.type('cat /note.txt'); time.sleep(2)
m.shot('rb2')                     # 期望看到 hello from MiniOS v1.19
m.type('linux14'); time.sleep(25) # 回归环境下补跑 dlopen
m.shot('l14b')
m.s.close()
print('fix shots done')
