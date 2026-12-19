#!/usr/bin/env python3
"""M6b e26g（19:00 大肥鱼巡查接手轮 v1.89.2）：e26c 首个 pthread 成功（ret=44）后火狐
静默消失，且 [clone]/[exit] 跟踪只上屏不进串口。本轮：clone/exit/mmap/futex 四路
跟踪补串口镜像（serial_puthex64 新增），重跑抓「谁在何时退出、退出码多少」。
判读：串口日志应出现 [clone]×N、[exit] main/killthr/thread 之一，定位静默退场路径。
硬约束：-m 1G（128M 假故障 libpthread ENOMEM）。"""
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
        '-serial file:/tmp/e26g_serial.log -display none -monitor unix:/tmp/qmon2,server,nowait '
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
    m.shot(f'e26g_reg_{i*2+2:03d}s')

# 第二段：GUI 尝试，看 display 关是否松动
m.type('ffx -no-remote', delay=0.25)
for i in range(30):
    time.sleep(2)
    m.shot(f'e26g_gui_{i*2+2:03d}s')

m.shot('e26g_final')
m.cmd('quit')
time.sleep(2)
print('M6B EXE26B POLL DONE')
