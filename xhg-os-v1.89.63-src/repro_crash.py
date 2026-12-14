#!/usr/bin/env python3
"""批量复现「开机太早跑 linux2 崩溃」：每次冷启动后立刻打字，检测红色报错。"""
import subprocess, time, os, sys, re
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

def trial(i, delay, extra_wait):
    subprocess.run(['pkill', '-f', 'qemu-system-x86_64'], capture_output=True)
    time.sleep(0.8)
    p = subprocess.Popen(['qemu-system-x86_64', '-cpu', 'core2duo', '-m', '16M',
                          '-net', 'none', '-display', 'none',
                          '-monitor', 'telnet:127.0.0.1:4444,server,nowait',
                          '-drive', f'format=raw,file={OS}/boot/floppy.img'],
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(0.5 + extra_wait)   # 等引导完成出提示符
    try:
        m = Mon()
        m.type('linux2', delay=delay)
        time.sleep(1.5)
        m.shot(f'trial_{i}')
        time.sleep(0.4)
        ppm = f'{TMP}/trial_{i}.ppm'
        rr = red_ratio(ppm)
        im = Image.open(ppm)
        im.save(f'{TMP}/trial_{i}.png')
        print(f'trial {i}: delay={delay} wait={extra_wait} red_ratio={rr:.5f} -> {"CRASH?" if rr > 0.001 else "ok"}', flush=True)
        return rr > 0.001
    except Exception as e:
        print(f'trial {i}: monitor error {e}', flush=True)
        return False
    finally:
        p.terminate()

if __name__ == '__main__':
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 6
    for i in range(1, n + 1):
        trial(i, 0.03, 0.0)
