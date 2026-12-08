#!/usr/bin/env python3
"""通过 QEMU monitor 逐键打字 + 截图"""
import socket, sys, time

TMP = '/root/workspace/29d6d5b8-831e-4168-9015-ef2991d84c44/.tmp'

class Mon:
    def __init__(self, unix='/tmp/qmon2', tcp=('127.0.0.1', 4444)):
        # 沙箱重置后 unix monitor 套接字建不起来，自动回退 telnet(TCP) 监视器
        try:
            self.s = socket.socket(socket.AF_UNIX)
            self.s.connect(unix)
        except OSError:
            self.s = socket.socket(socket.AF_INET)
            self.s.connect(tcp)
        self.s.settimeout(0.5)          # 横幅没来也别卡死
        self.f = self.s.makefile('rwb', buffering=0)
        try:
            self.f.read(65536)
        except (socket.timeout, OSError):
            pass
        self.s.settimeout(5)
    def cmd(self, c):
        self.f.write((c + '\n').encode())
        time.sleep(0.05)
        try:
            return self.f.read(65536)
        except (socket.timeout, OSError):
            return b''
    def type(self, text, delay=0.12):
        keymap = {' ': 'spc', ';': 'semicolon', '-': 'minus', '.': 'dot',
                  '/': 'slash', '=': 'equal', '|': 'shift-backslash',
                  '_': 'shift-minus', ':': 'shift-semicolon',
                  '[': 'bracket_left', ']': 'bracket_right',
                  '>': 'shift-dot', '<': 'shift-comma'}
        for ch in text:
            if ch.isupper():                      # v1.29：大写 = shift-小写
                k = 'shift-' + ch.lower()
            else:
                k = keymap.get(ch, ch)
            self.cmd('sendkey ' + k)
            time.sleep(delay)
        self.cmd('sendkey ret')
        time.sleep(delay * 2)
    def shot(self, name):
        self.cmd('screendump %s/%s.ppm' % (TMP, name))
        time.sleep(0.6)

if __name__ == '__main__':
    m = Mon()
    for line in sys.argv[1:]:
        if line.startswith('SHOT:'):
            m.shot(line[5:])
        elif line.startswith('WAIT:'):
            time.sleep(float(line[5:]))
        elif line:                      # 空串只截图不打字，别把回车漏进虚拟机
            m.type(line)
    m.s.close()
