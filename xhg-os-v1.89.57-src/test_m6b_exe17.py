#!/usr/bin/env python3
"""M6b e16（监督接手轮）：e15 判读 = DISPLAY=:0 后推进到 libxul 大映射阶段，
新堵点 = 用户态写空指针 PAGE FAULT at 0 (err 7) rip=0x1059759B。
err=7 = 写 present 只读页；libxul 第一个 LOAD 段 vaddr 0..0x5f5248 只读，
写空指针正好落此。本轮故障 halt 后寄存器冻结，用 QEMU 监视器
info registers + x/8i 抓真实故障指令与寄存器现场，定位空指针来源。"""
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
        '-serial file:/tmp/e17_serial.log -display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_m6b_exe17.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
time.sleep(50)
m = Mon()
m.type('boot', delay=0.25)
time.sleep(45)

# 第一段：--version 回归（确认现场未变）
m.type('export DISPLAY=:0', delay=0.25)
time.sleep(3)
m.type('ffx --version', delay=0.25)
for i in range(15):
    time.sleep(2)
    m.shot(f'e17_reg_{i*2+2:03d}s')

# 第二段：GUI 尝试，等故障 halt
m.type('ffx -no-remote', delay=0.25)
for i in range(30):
    time.sleep(2)
    m.shot(f'e17_gui_{i*2+2:03d}s')

# 故障已 halt，抓寄存器与故障指令反汇编
regs = m.cmd('info registers')
open('/tmp/e17_info_registers.txt', 'wb').write(regs)
print('INFO REGISTERS captured:', len(regs), 'bytes')
for addr in ('0x10597590', '0x1059759b'):
    dis = m.cmd('x /12i ' + addr)
    open('/tmp/e17_dis_%s.txt' % addr[2:], 'wb').write(dis)
    print('DIS %s captured: %d bytes' % (addr, len(dis)))
m.shot('e17_fault_regs')
m.cmd('quit')
time.sleep(2)
print('M6B EXE17 POLL DONE')
