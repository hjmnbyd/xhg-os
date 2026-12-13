import socket, sys, time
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
        for ch in text:
            k = 'shift-'+ch.lower() if ch.isupper() else ('spc' if ch==' ' else ch)
            self.cmd('sendkey '+k); time.sleep(delay)
        self.cmd('sendkey ret'); time.sleep(0.3)
    def shot(self, name):
        self.cmd('screendump %s/%s.ppm' % (TMP, name)); time.sleep(0.8)
m = Mon(); time.sleep(1)
m.type('linux6'); time.sleep(8); m.shot('ctl6')
m.s.close()
