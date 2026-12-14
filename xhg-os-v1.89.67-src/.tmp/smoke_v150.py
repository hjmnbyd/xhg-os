#!/usr/bin/env python3
"""v1.50 部署包无头冒烟：包内镜像开机，POST 11/11（全速，勿带 icount）"""
import socket, time, subprocess, sys

TMP = '/root/workspace/29d6d5b8-831e-4168-9015-ef2991d84c44/.tmp'

proc = subprocess.Popen(['qemu-system-x86_64','-cpu','core2duo','-m','16M','-net','none',
    '-drive','format=raw,file=/tmp/dep150/boot/floppy.img',
    '-drive','format=raw,file=/tmp/dep150/boot/disk2.img',
    '-monitor','telnet:127.0.0.1:4478,server,nowait','-display','none',
    '-no-reboot'],
    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
time.sleep(45)

s = socket.create_connection(('127.0.0.1', 4478), timeout=5)
s.settimeout(0.5)
f = s.makefile('rwb', buffering=0)
try: f.read(65536)
except Exception: pass
f.write(b'screendump %s/smoke150.ppm\n' % TMP.encode()); time.sleep(1)
f.write(b'system_powerdown\n'); time.sleep(2)
proc.kill()

from PIL import Image
im = Image.open(f'{TMP}/smoke150.ppm')
im.save('/root/workspace/projects/2977790/.tmp/smoke150.png')
print('smoke shot saved')
