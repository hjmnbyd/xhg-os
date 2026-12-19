#!/usr/bin/env python3
"""M6b e26i（12-09 三号班 00:23 v1.89.6）：e26h 探针已埋好但上跑被脚本
超时杀在加载中段，未达 glxtest 崩溃点。本轮重跑并放宽等待：串口轮询
直到出现第二个 [stk]（glxtest 落栈）或 [pf]（故障倾倒）或超时 8 分钟。
判读：对比 glxtest 的 [stk] 落栈布局 vs [pf] blk 故障时同一块，
区分「内核写错 envp」vs「落栈后被改」。硬约束：-m 1G。"""
import subprocess, time, sys, os
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

OS = '/root/workspace/projects/2977790/os'
os.chdir(OS)
SER = '/tmp/e26i_serial.log'
subprocess.run("pkill -f 'qemu-system-x86_64 -cp[u]'", shell=True)
time.sleep(2)
if os.path.exists(SER):
    os.remove(SER)
qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 1G -smp 2 '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-drive format=raw,file=boot/disk3.img '
        '-serial file:' + SER + ' -display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_m6b_exe26i.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
time.sleep(50)
m = Mon()
m.type('boot', delay=0.25)
time.sleep(45)

m.type('export DISPLAY=:0', delay=0.25)
time.sleep(3)
m.type('ffx -no-remote', delay=0.25)

# 串口轮询：第二个 [stk] / [pf] / PAGE FAULT，最长 8 分钟
hit = ''
for i in range(160):
    time.sleep(3)
    try:
        log = open(SER, 'rb').read().decode('utf-8', 'replace')
    except FileNotFoundError:
        log = ''
    n_stk = log.count('[stk]')
    if '[pf]' in log:
        hit = 'pf'
        time.sleep(5)          # 让倾倒打完
        m.shot('e26i_pf_dump')
        break
    if n_stk >= 2:
        hit = 'stk2'
        # glxtest 已落栈，继续等崩溃帧，最多再等 60s
        for j in range(20):
            time.sleep(3)
            log = open(SER, 'rb').read().decode('utf-8', 'replace')
            if '[pf]' in log or 'PAGE FAULT' in log:
                hit = 'stk2+pf'
                time.sleep(5)
                break
        break
    if i % 10 == 0:
        m.shot(f'e26i_gui_{i*3:03d}s')

log = open(SER, 'rb').read().decode('utf-8', 'replace') if os.path.exists(SER) else ''
print('E26I RESULT hit=%s stk_count=%d pf=%s len=%d' %
      (hit, log.count('[stk]'), '[pf]' in log, len(log)))
m.shot('e26i_final')
m.cmd('quit')
time.sleep(2)
print('M6B EXE26I DONE')
