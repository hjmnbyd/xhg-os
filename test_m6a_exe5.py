#!/usr/bin/env python3
"""M6a 复测轮 v5（v1.83b NOFILE 256 + procfs pid*128 编码）：-m 1G + disk3。
v4 已确认 readlink(/proc/self/exe) 生效、越过应用目录定位；
新堵点 XPCOMGlueLoad libsmime3.so EMFILE——本轮验证 fd 扩容后能否继续。"""
import subprocess, time, sys, os
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

OS = '/root/workspace/projects/2977790/os'
os.chdir(OS)
subprocess.run("pkill -f 'qemu-system-x86_64 -cpu'", shell=True)
time.sleep(2)
qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 1G -smp 2 '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-drive format=raw,file=boot/disk3.img '
        '-display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_m6a_exe5.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
time.sleep(50)
m = Mon()
m.type('boot', delay=0.25)
time.sleep(45)
m.type('ffx', delay=0.25)
# 前 40 秒：每 2 秒一张
for i in range(20):
    time.sleep(2)
    m.shot(f'e5_{i*2+2:03d}s')
# 之后每 15 秒补拍 5 分钟
for i in range(20):
    time.sleep(15)
    m.shot(f'e5_slow_{i+1:02d}')
m.cmd('quit')
time.sleep(2)
print('M6A EXE5 POLL DONE')
