#!/usr/bin/env python3
"""M6b e14：e13 判读 = 回归绿 + GTK setuid 拦截已消失（v1.86 生效），
新堵点 = "no DISPLAY environment variable specified"。
本轮先 export DISPLAY=:0（shell v1.29 起支持，glibc getenv 可读），
再 ffx --version 回归，最后 ffx -no-remote GUI。
判读重点：XOpenDisplay 桩（/dev/fb0 直通）是否被走到、GTK 初始化是否继续推进、画出什么。"""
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
        '-serial file:/tmp/e14_serial.log -display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_m6b_exe14.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
time.sleep(50)
m = Mon()
m.type('boot', delay=0.25)
time.sleep(45)

# 第一段：--version 回归（确认 export 不影响 M6a）
m.type('export DISPLAY=:0', delay=0.25)
time.sleep(3)
m.type('ffx --version', delay=0.25)
for i in range(15):
    time.sleep(2)
    m.shot(f'e14_reg_{i*2+2:03d}s')

# 第二段：GUI 尝试（DISPLAY 已在环境中）
m.type('ffx -no-remote', delay=0.25)
for i in range(30):
    time.sleep(2)
    m.shot(f'e14_gui_{i*2+2:03d}s')
# 之后每 15 秒补拍 5 分钟
for i in range(20):
    time.sleep(15)
    m.shot(f'e14_slow_{i+1:02d}')
m.cmd('quit')
time.sleep(2)
print('M6B EXE14 POLL DONE')
