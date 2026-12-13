#!/usr/bin/env python3
"""v1.32 补测：真正的重启持久化验证（linux5 写 MFS -> system_reset -> mcat）"""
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

m = Mon(); time.sleep(3)              # 等启动
m.type('linux5'); time.sleep(12)      # 文件演示：往 MFS 写 /note.txt（非交互）
m.cmd('system_reset'); time.sleep(8)  # 监视器真重启
m.type('mcat /note.txt'); time.sleep(2)
m.shot('rb3')                         # 期望看到 note.txt 内容还在
m.type('linux14'); time.sleep(25)     # 重启后再跑一次 dlopen
m.shot('l14c')
m.s.close()
print('rb shots done')
