#!/usr/bin/env python3
"""M6a 实测轮：-m 1G + disk3（副通道主盘），跑 ffx（firefox-bin --version）。
验收口径：动态链接 + main 启动，输出 Mozilla Firefox 版本串即 M6a 达成。
libxul 157MB 多扇区读盘，轮询截图最长 15 分钟。"""
import subprocess, time, sys, os
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

OS = '/root/workspace/projects/2977790/os'
os.chdir(OS)
subprocess.run("pkill -f 'qemu-system-x86'", shell=True)
time.sleep(2)
qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 1G -smp 2 '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-drive format=raw,file=boot/disk3.img '
        '-display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_m6a_ffx.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
time.sleep(50)
m = Mon()
m.type('boot', delay=0.25)
time.sleep(45)
m.shot('m6a_ffx_desktop')
m.type('ffx', delay=0.25)
# 读 libxul 157MB + 全依赖链，轮询 15 分钟
for i in range(15):
    time.sleep(60)
    m.shot(f'm6a_ffx_{i+1:02d}min')
m.cmd('quit')
time.sleep(2)
print('M6A FFX POLL DONE')
