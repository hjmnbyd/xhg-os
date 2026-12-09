#!/usr/bin/env python3
"""带 -d int 日志复现崩溃，命中后保留日志。"""
import subprocess, time, os, sys
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon
from PIL import Image

TMP = '/root/workspace/29d6d5b8-831e-4168-9015-ef2991d84c44/.tmp'
OS = '/root/workspace/projects/2977790/os'

def red_ratio(ppm):
    im = Image.open(ppm).convert('RGB')
    n = red = 0
    for px in im.getdata():
        r, g, b = px
        n += 1
        if r > 180 and g < 90 and b < 90:
            red += 1
    return red / max(n, 1)

for i in range(1, 15):
    subprocess.run(['pkill', '-f', 'qemu-system-x86_64'], capture_output=True)
    time.sleep(0.8)
    if os.path.exists('/tmp/int.log'):
        os.remove('/tmp/int.log')
    p = subprocess.Popen(['qemu-system-x86_64', '-cpu', 'core2duo', '-m', '16M',
                          '-net', 'none', '-display', 'none',
                          '-monitor', 'unix:/tmp/qmon2,server,nowait',
                          '-d', 'int', '-D', '/tmp/int.log',
                          '-drive', f'format=raw,file={OS}/boot/floppy.img'],
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(0.5)
    try:
        m = Mon()
        m.type('linux2', delay=0.03)
        time.sleep(1.5)
        m.shot(f'dbg_{i}')
        time.sleep(0.4)
        rr = red_ratio(f'{TMP}/dbg_{i}.ppm')
        sz = os.path.getsize('/tmp/int.log') if os.path.exists('/tmp/int.log') else 0
        print(f'trial {i}: red={rr:.5f} intlog={sz}', flush=True)
        if rr > 0.001:
            print('CRASH captured, log kept at /tmp/int.log', flush=True)
            subprocess.run(['cp', '/tmp/int.log', f'{TMP}/int_crash.log'])
            p.terminate()
            break
    except Exception as e:
        print(f'trial {i}: {e}', flush=True)
    p.terminate()
