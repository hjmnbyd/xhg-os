#!/usr/bin/env python3
"""v1.89.26 pending_wake 落码回归（二号班 20:55）：sched.c 动了 block/wake
状态机，按验收单红线先跑 pthread create→join（linuxpt）+ wait4/futex
调度演示（linuxsch），全绿才放行 20 轮压测批。-m 1G 唯一合法工况。"""
import subprocess, time, sys, os
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

OS = '/root/workspace/projects/2977790/os'
SER = '/tmp/reg_pwx_serial.log'
MON = '/tmp/qmon_reg_pwx'
for p in (SER, MON):
    if os.path.exists(p):
        os.remove(p)

qcmd = (f'/usr/bin/qemu-system-x86_64 -cpu core2duo -m 1G -smp 2 '
        f'-drive format=raw,file=/tmp/ab_img/floppy.img '
        f'-drive format=raw,file=/tmp/ab_img/disk2.img '
        f'-drive format=raw,file=/tmp/ab_img/disk3.img '
        f'-serial file:{SER} -display none '
        f'-monitor unix:{MON},server,nowait '
        f'> /tmp/reg_pwx_qemu.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
time.sleep(50)
m = Mon(unix=MON)
m.type('boot', delay=0.25)
time.sleep(20)

def read_ser():
    try:
        return open(SER, 'rb').read().decode('utf-8', 'replace')
    except FileNotFoundError:
        return ''

ok = {}
m.type('linuxpt', delay=0.25)
for _ in range(20):
    time.sleep(3)
    if 'threads done' in read_ser():
        break
log = read_ser()
ok['linuxpt'] = 'threads done counter=10000' in log
m.type('linuxsch', delay=0.25)
for _ in range(25):
    time.sleep(3)
    if 'sch done' in read_ser():
        break
log = read_ser()
ok['linuxsch'] = 'sch done' in log and 'FAIL' not in log
print('linuxpt:', 'PASS' if ok['linuxpt'] else 'FAIL')
print('linuxsch:', 'PASS' if ok['linuxsch'] else 'FAIL')
try:
    m.type('quit', delay=0.2)
except Exception:
    subprocess.run("pkill -f 'ab_img'", shell=True)
time.sleep(2)
subprocess.run("pkill -f 'ab_img'", shell=True)
tail = read_ser()[-600:]
print('--- serial tail ---')
print(tail)
sys.exit(0 if all(ok.values()) else 1)
