#!/usr/bin/env python3
"""诊断：带 e1000/netdev 直接冷启动（无救援路径），验证是否网卡导致开机卡死。
对照 regress_v1741.py 配方，仅多加 -netdev/-device e1000。
"""
import subprocess, time, sys
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

subprocess.run("pkill -f '^/usr/bin/qemu-system'", shell=True); time.sleep(2)
qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 128M -smp 2 '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-netdev user,id=n0 -device e1000,netdev=n0,romfile= '
        '-display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_diag.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd='/root/workspace/projects/2977790/os')
time.sleep(5)
m = Mon()
time.sleep(33)          # 回归配方：此时应已到 shell（fail_count=0 时 1 秒菜单自动过）
m.shot('diag_e1')
time.sleep(30)          # 再给 30s 余量
m.shot('diag_e2')
m.cmd('quit')
time.sleep(2)
print('DIAG DONE')
