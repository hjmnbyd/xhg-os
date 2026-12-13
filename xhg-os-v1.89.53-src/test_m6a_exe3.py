#!/usr/bin/env python3
"""M6a 复测轮 v3（v1.82 /proc/self/exe）：-m 1G + disk3，跑 ffx --version。
v2 教训：128M 下 ld.so 映射完 libxul 后 mmap 区耗尽，libpthread 映射失败
（code 127）——M5 验收过的 1G 路径是火狐链接阶段的实际需求，按当班先例用 1G。
前 40 秒每 2 秒一张密集截图，之后每 15 秒补拍至 10 分钟。"""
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
        '> /tmp/qemu_m6a_exe3.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
time.sleep(50)
m = Mon()
m.type('boot', delay=0.25)
time.sleep(45)
m.type('ffx', delay=0.25)
# 前 40 秒：每 2 秒一张（抓 interp/loading/版本输出）
for i in range(20):
    time.sleep(2)
    m.shot(f'e3_{i*2+2:03d}s')
# 之后每 15 秒补拍到 10 分钟（防慢路径）
for i in range(38):
    time.sleep(15)
    m.shot(f'e3_slow_{i+1:02d}')
m.cmd('quit')
time.sleep(2)
print('M6A EXE3 POLL DONE')
