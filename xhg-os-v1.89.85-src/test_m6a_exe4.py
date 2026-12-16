#!/usr/bin/env python3
"""M6a 复测轮 v4（v1.83 pending exe 落账修复）：-m 1G + disk3，跑 ffx --version。
v1.82 根因：shell 写 proc_cur()->exe_path 后 linux_exec→proc_create_main 清账抹掉；
v1.83 改 pending 账本，清账后落账。readlink exe 分支有 [ex] 调试行可验证。"""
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
        '> /tmp/qemu_m6a_exe4.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
time.sleep(50)
m = Mon()
m.type('boot', delay=0.25)
time.sleep(45)
m.type('ffx', delay=0.25)
# 前 40 秒：每 2 秒一张
for i in range(20):
    time.sleep(2)
    m.shot(f'e4_{i*2+2:03d}s')
# 之后每 15 秒补拍 5 分钟
for i in range(20):
    time.sleep(15)
    m.shot(f'e4_slow_{i+1:02d}')
m.cmd('quit')
time.sleep(2)
print('M6A EXE4 POLL DONE')
