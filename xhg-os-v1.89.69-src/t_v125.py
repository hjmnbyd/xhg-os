#!/usr/bin/env python3
"""v1.25 验收：busybox ls / + linux10（glibc_fs）+ 快速回归"""
import subprocess, time, sys, os
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon
from PIL import Image

TMP = '/root/workspace/29d6d5b8-831e-4168-9015-ef2991d84c44/.tmp'
OS = '/root/workspace/projects/2977790/os'

def start():
    subprocess.run(['pkill', '-f', 'qemu-system-x86_64'], capture_output=True)
    time.sleep(0.8)
    p = subprocess.Popen(['qemu-system-x86_64', '-cpu', 'core2duo', '-m', '64M',
                          '-net', 'none', '-display', 'none',
                          '-monitor', 'telnet:127.0.0.1:4444,server,nowait',
                          '-drive', f'format=raw,file={OS}/boot/floppy.img'],
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(2.0)   # 等引导出提示符
    return p

def shot_ppm_text(m, name):
    """截图并做粗略 OCR 替代：转 PNG 供查看；同时返回像素非黑行数估计"""
    m.shot(name)
    ppm = f'{TMP}/{name}.ppm'
    im = Image.open(ppm)
    im.save(f'{TMP}/{name}.png')
    return f'{TMP}/{name}.png'

if __name__ == '__main__':
    cmds = sys.argv[1:] or ['busybox ls /', 'SHOT:v125_bb_ls',
                            'linux10', 'SHOT:v125_fs',
                            'echo hello-regress', 'SHOT:v125_echo']
    p = start()
    try:
        m = None
        for attempt in range(10):
            try:
                m = Mon()
                break
            except OSError:
                time.sleep(0.5)
        if m is None:
            raise RuntimeError('monitor not reachable')
        i = 0
        while i < len(cmds):
            c = cmds[i]
            if c.startswith('SHOT:'):
                shot_ppm_text(m, c[5:])
            elif c.startswith('WAIT:'):
                time.sleep(float(c[5:]))
            else:
                m.type(c)
                time.sleep(1.2)
            i += 1
        time.sleep(0.5)
    finally:
        p.terminate()
    print('done')
