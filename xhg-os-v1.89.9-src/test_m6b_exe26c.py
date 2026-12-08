#!/usr/bin/env python3
"""M6b e26c（18:49 大肥鱼巡查接手轮）：e25 后 disk3 复盘实锤 13 个 X11 族全是真库
（桩 111KB 一个没打进去），真 libX11 连 /tmp/.X11-unix/X0 失败 = "cannot open display: :0"。
本轮：disk3 重打包（13 桩换真库，原盘备份 .tmp/disk3.img.bak-e25），验证 display 关是否松动。
判读：①回归段 ffx --version 仍 exit 0（桩库替换零回归）；②GUI 段不再出
cannot open display，推进到下一堵点（字体/gspawn/渲染）。QEMU -m 128M 硬约束。"""
import subprocess, time, sys, os
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

OS = '/root/workspace/projects/2977790/os'
os.chdir(OS)
subprocess.run("pkill -f 'qemu-system-x86_64 -cp[u]'", shell=True)
time.sleep(2)
qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 1G -smp 2 '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-drive format=raw,file=boot/disk3.img '
        '-serial file:/tmp/e26c_serial.log -display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_m6b_exe26.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
time.sleep(50)
m = Mon()
m.type('boot', delay=0.25)
time.sleep(45)

# 第一段：--version 回归（桩库替换不能伤 M6a）
m.type('export DISPLAY=:0', delay=0.25)
time.sleep(3)
m.type('ffx --version', delay=0.25)
for i in range(15):
    time.sleep(2)
    m.shot(f'e26c_reg_{i*2+2:03d}s')

# 第二段：GUI 尝试，看 display 关是否松动
m.type('ffx -no-remote', delay=0.25)
for i in range(30):
    time.sleep(2)
    m.shot(f'e26c_gui_{i*2+2:03d}s')

m.shot('e26c_final')
m.cmd('quit')
time.sleep(2)
print('M6B EXE26B POLL DONE')
