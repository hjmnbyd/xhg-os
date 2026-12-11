#!/usr/bin/env python3
"""跑一次 linux 探针程序并截图。"""
import subprocess, time, sys
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

TMP = '/root/workspace/29d6d5b8-831e-4168-9015-ef2991d84c44/.tmp'
OS = '/root/workspace/projects/2977790/os'

subprocess.run(['pkill', '-f', 'qemu-system-x86'], capture_output=True)
time.sleep(0.8)
p = subprocess.Popen(['qemu-system-x86_64', '-cpu', 'core2duo', '-m', '16M', '-net', 'none',
                      '-display', 'none', '-monitor', 'unix:/tmp/qmon2,server,nowait',
                      '-drive', f'format=raw,file={OS}/boot/floppy.img'],
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
try:
    time.sleep(0.6)
    m = Mon()
    m.type(sys.argv[1] if len(sys.argv) > 1 else 'linux', delay=0.05)
    time.sleep(2.5)
    m.shot('csprobe')
finally:
    p.terminate()
print('done')
