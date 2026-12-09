#!/usr/bin/env python3
"""M6b e26k（12-09 大肥鱼 02:23 班）：e26j 挂死复跑定性——v1.89.7 arena 版 GUI 段 glxtest exec 中途停滞，先确认是否确定性复现。
根因：vfork 子 exec 分家时 build_child_cr3 的 pd[3..25] 恒等映射，
装载器清用户区全写在父 firefox 的活物理内存上 → 父跳零页。
修复：build_exec_cr3（arena 私有页表+scratch，物理与父分家）+
vm_user_reset 保物理页 + arena 恒等窗口 PD[35..63] + KPTI 影子参数化。
验收两关：
  1. ffx --version 回归全绿（spawn 路径基本功能）；
  2. ffx -no-remote GUI 起来后不再跳零页（[pf]/PAGE FAULT 不出现，
     稳定跑满观察窗）。
硬约束：-m 1G。另注意本版编译从 -Os 改 -Oz（内核顶爆 0x3D000 硬能力，
-Oz 降到 209624B），arena 修复与编译参数一次验收。"""
import subprocess, time, sys, os
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

OS = '/root/workspace/projects/2977790/os'
os.chdir(OS)
SER = '/tmp/e26k_serial.log'
subprocess.run("pkill -f 'qemu-system-x86_64 -cp[u]'", shell=True)
time.sleep(2)
if os.path.exists(SER):
    os.remove(SER)
qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 1G -smp 2 '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-drive format=raw,file=boot/disk3.img '
        '-serial file:' + SER + ' -display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_m6b_exe26k.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
time.sleep(50)
m = Mon()
m.type('boot', delay=0.25)
time.sleep(45)

# ---- 第一关：ffx --version 回归 ----
m.type('export DISPLAY=:0', delay=0.25)
time.sleep(3)
m.type('ffx --version', delay=0.25)
time.sleep(40)
m.shot('e26k_version')

# ---- 第二关：GUI 起飞，观察窗 8 分钟 ----
m.type('ffx -no-remote', delay=0.25)

hit = ''
for i in range(160):
    time.sleep(3)
    try:
        log = open(SER, 'rb').read().decode('utf-8', 'replace')
    except FileNotFoundError:
        log = ''
    if '[pf]' in log or 'PAGE FAULT' in log:
        hit = 'pf'
        time.sleep(5)
        m.shot('e26k_pf_dump')
        break
    if i % 10 == 0:
        m.shot(f'e26k_gui_{i*3:03d}s')

log = open(SER, 'rb').read().decode('utf-8', 'replace') if os.path.exists(SER) else ''
print('E26J RESULT hit=%s pf=%s fault=%s len=%d' %
      (hit, '[pf]' in log, 'PAGE FAULT' in log, len(log)))
m.shot('e26k_final')
m.cmd('quit')
time.sleep(2)
print('M6B EXE26K DONE')
