#!/usr/bin/env python3
"""通过 QEMU telnet monitor 逐键打字 + 截图（v1.24 夜间轮用）"""
import socket, sys, time

TMP = '/root/workspace/projects/2977790/.tmp'

class Mon:
    def __init__(self, quiet=False):
        self.s = socket.create_connection(('127.0.0.1', 4444), timeout=5)
        self.s.settimeout(0.5)
        self.quiet = quiet
        try:
            self.s.recv(65536)          # 吃掉欢迎语
        except (socket.timeout, OSError):
            pass
        self.s.settimeout(5)

    def cmd(self, c):
        self.s.sendall((c + '\n').encode())
        time.sleep(0.05)
        try:
            return self.s.recv(65536)
        except (socket.timeout, OSError):
            return b''

    def type(self, text, delay=0.12):
        keymap = {' ': 'spc', ';': 'semicolon', '-': 'minus', '.': 'dot',
                  '/': 'slash', '=': 'equal', '|': 'shift-backslash',
                  '_': 'shift-minus', ':': 'shift-semicolon'}
        for ch in text:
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
        else:
            m.type(line)
    m.s.close()
