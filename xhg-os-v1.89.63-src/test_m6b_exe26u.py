#!/usr/bin/env python3
"""M6b e26u（12-09 大肥鱼 06-08 班：v1.89.11 pf 行补 task 号，判 ld.so+0xa60d pf 父/子归属。
原 e26t 注释：12-09 凌晨（12-09 大肥鱼 04-08 班）：A/B 对照：-smp 1 单核跑，判 ffload 停滞竞态是否 SMP 相关。
背景：v1.89.8 清区修复后 e26l 不再 pf（e26k 实锤清区循环 #PF 已消），
但 GUI 段 glxtest exec 在 [exec] path= 后静默停滞（ffload ok 不出现，
串口 3 分钟无新帧，QEMU 满负荷，桌面时钟正常走）。e26j 同样停滞。
本跑同条件 -smp 1 复现 e26p 的用户态 pf（rip=ld.so+0xa60d），
内核 [pf] 行已补 cr2/err，串口新增 [open] 路径行可对照 [mm] mmap
行定库基址。验收参照：抓到 [pf] cr2= 即达标。
"""
import subprocess, time, sys, os
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

OS = '/root/workspace/projects/2977790/os'
os.chdir(OS)
SER = '/tmp/e26u_serial.log'
REG = '/tmp/e26u_regs.txt'
subprocess.run("pkill -f 'qemu-system-x86_64 -cp[u]'", shell=True)
time.sleep(2)
if os.path.exists(SER):
    os.remove(SER)
qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 1G -smp 1 '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-drive format=raw,file=boot/disk3.img '
        '-serial file:' + SER + ' -display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_m6b_exe26u.log 2>&1 &')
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
m.shot('e26u_version')

# ---- 第二关：GUI 起飞，带停滞诊断 ----
m.type('ffx -no-remote', delay=0.25)

hit = ''
last_len = 0
stall_ticks = 0
dumped = False
for i in range(160):
    time.sleep(3)
    try:
        log = open(SER, 'rb').read().decode('utf-8', 'replace')
    except FileNotFoundError:
        log = ''
    if '[pf]' in log or 'PAGE FAULT' in log:
        hit = 'pf'
        time.sleep(5)
        try:
            m.shot('e26u_pf_dump')
        except Exception:
            pass
        break
    cur = len(log)
    if cur != last_len:
        last_len = cur
        stall_ticks = 0
    else:
        stall_ticks += 1
    if stall_ticks == 20 and not dumped:      # 60 秒无新帧：抓现场
        dumped = True
        hit = 'stall'
        try:
            with open(REG, 'w') as f:
                for cpu in ('0', '1'):
                    f.write('==== cpu%s ====\n' % cpu)
                    f.write(m.cmd('cpu ' + cpu).decode('utf-8', 'replace'))
                    f.write(m.cmd('info registers').decode('utf-8', 'replace'))
            m.shot('e26u_stall')
        except Exception:
            pass
        break
    if i % 10 == 0:
        try:
            m.shot(f'e26u_gui_{i*3:03d}s')
        except Exception:
            hit = hit or 'mondead'
            break

log = open(SER, 'rb').read().decode('utf-8', 'replace') if os.path.exists(SER) else ''
print('E26M RESULT hit=%s pf=%s len=%d dumped=%s' %
      (hit, '[pf]' in log, len(log), dumped))

try:
    m.cmd('quit')
except Exception:
    pass
time.sleep(3)
print('M6B EXE26M DONE')
