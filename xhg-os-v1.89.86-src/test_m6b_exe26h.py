#!/usr/bin/env python3
"""M6b e26h（23:04 大肥鱼班次 v1.89.6）：e26g 定案 glxtest 崩点 =
ld.so process_envvars 读 envp 野指针 0xF2（rip=0x8158F5）。本轮给
linux_stack_init 落栈后回读整块（[stk]+逐值倾倒）、pf 停机路径倾倒
同一块（[pf] blk），对照区分「内核写错」vs「落栈后被改」。
GUI 先行抓崩溃，串口日志直接轮询。硬约束：-m 1G。"""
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
        '-serial file:/tmp/e26h_serial.log -display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_m6b_exe26h.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
time.sleep(50)
m = Mon()
m.type('boot', delay=0.25)
time.sleep(45)

m.type('export DISPLAY=:0', delay=0.25)
time.sleep(3)
m.type('ffx -no-remote', delay=0.25)
# GUI 段：轮询串口抓 [stk]/[pf]，同时留截图
hit = False
for i in range(40):
    time.sleep(2)
    m.shot(f'e26h_gui_{i*2+2:03d}s')
    try:
        log = open('/tmp/e26h_serial.log', 'rb').read().decode('utf-8', 'replace')
    except FileNotFoundError:
        log = ''
    if '[pf]' in log and not hit:
        hit = True
        print('PF HIT at t=%ds' % (i*2+2))
        time.sleep(4)   # 让倾倒打完
        m.shot('e26h_pf_dump')
        break

# 崩溃后再补 --version 回归（若 shell 还活着）
m.shot('e26h_after')
m.type('\n', delay=0.25)
time.sleep(2)
m.type('ffx --version', delay=0.25)
for i in range(10):
    time.sleep(2)
    m.shot(f'e26h_reg_{i*2+2:03d}s')

m.shot('e26h_final')
m.cmd('quit')
time.sleep(2)
print('M6B EXE26H POLL DONE, pf_hit=%s' % hit)
