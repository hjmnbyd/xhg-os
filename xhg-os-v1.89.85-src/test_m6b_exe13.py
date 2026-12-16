#!/usr/bin/env python3
"""M6b e12：v1.86 加 COM1 串口镜像，[uid] 行全量落盘 /tmp/e13_serial.log。
先 ffx --version 回归（桩库替换后 M6a 必须仍绿），再 ffx -no-remote 试 GUI 路径。
判读重点：dlopen 桩库是否过、XOpenDisplay 后初始化序列、GUI 早期帧。"""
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
        '-serial file:/tmp/e13_serial.log -display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_m6b_exe13.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
time.sleep(50)
m = Mon()
m.type('boot', delay=0.25)
time.sleep(45)

# 第一段：--version 回归（桩库在位）
m.type('ffx --version', delay=0.25)
for i in range(15):
    time.sleep(2)
    m.shot(f'e13_reg_{i*2+2:03d}s')

# 第二段：GUI 尝试
m.type('ffx -no-remote', delay=0.25)
for i in range(30):
    time.sleep(2)
    m.shot(f'e13_gui_{i*2+2:03d}s')
# 之后每 15 秒补拍 5 分钟
for i in range(20):
    time.sleep(15)
    m.shot(f'e13_slow_{i+1:02d}')
m.cmd('quit')
time.sleep(2)
print('M6B EXE12 POLL DONE')
