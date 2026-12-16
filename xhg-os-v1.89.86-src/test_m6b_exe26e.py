#!/usr/bin/env python3
"""M6b e26e（二号班 20:2x 轮 v1.89.3）：内核补 CLONE_VFORK 语义——vfork 父挂起、
子 exec 前分家（私有页表）、exec 成功/退场唤醒父；futex blk 打印加用户 RIP。
判读：[vfork] parent blk → child exec split/ENOENT → 子 [exit] → parent wake，
火狐不再卡死在 futex 0xffffffff；新 RIP 定位 task=2 的 0xffffffff 等待者。
硬约束：-m 1G。"""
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
        '-serial file:/tmp/e26e_serial.log -display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_m6b_exe26e.log 2>&1 &')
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
    m.shot(f'e26e_reg_{i*2+2:03d}s')

# 第二段：GUI 尝试，看 display 关是否松动
m.type('ffx -no-remote', delay=0.25)
for i in range(30):
    time.sleep(2)
    m.shot(f'e26e_gui_{i*2+2:03d}s')

m.shot('e26e_final')
m.cmd('quit')
time.sleep(2)
print('M6B EXE26B POLL DONE')
