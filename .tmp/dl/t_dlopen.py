#!/usr/bin/env python3
"""v1.32 dlopen 演示测试：跑 linux14，截图 + 红字检测"""
import socket, sys, time

TMP = '/root/workspace/projects/2977790/os/.tmp/dl'

class Mon:
    def __init__(self, tcp=('127.0.0.1', 4444)):
        self.s = socket.socket(socket.AF_INET)
        self.s.connect(tcp)
        self.s.settimeout(0.5)
        self.f = self.s.makefile('rwb', buffering=0)
        try: self.f.read(65536)
        except (socket.timeout, OSError): pass
        self.s.settimeout(5)
    def cmd(self, c):
        self.f.write((c + '\n').encode())
        time.sleep(0.05)
        try: return self.f.read(65536)
        except (socket.timeout, OSError): return b''
    def type(self, text, delay=0.12):
        keymap = {' ': 'spc', '.': 'dot', '/': 'slash', '-': 'minus', '=': 'equal'}
        for ch in text:
            k = 'shift-' + ch.lower() if ch.isupper() else keymap.get(ch, ch)
            self.cmd('sendkey ' + k)
            time.sleep(delay)
        self.cmd('sendkey ret')
        time.sleep(0.3)
    def shot(self, name):
        self.cmd('screendump %s/%s.ppm' % (TMP, name))
        time.sleep(0.8)

if __name__ == '__main__':
    m = Mon()
    time.sleep(1)
    m.type("linux14")
    time.sleep(6)          # 动态加载 + dlopen 需要时间（icount 限速）
    m.shot('dl1')
    time.sleep(2)
    m.shot('dl2')
    m.s.close()
