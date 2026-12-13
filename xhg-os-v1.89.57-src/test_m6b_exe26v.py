#!/usr/bin/env python3
"""M6b e26v（12-09 大肥鱼 12:23 班）：v1.89.15 探针首跑——ld.so RELR/DT_RELA 装载比对。
背景：pf 签名 cr2=0xbb89eb79e7eed236 跨批逐位复现且 8 字节垃圾在 ld.so 原文与
disk3 全镜像均不存在；xorshift32 全空间爆破零命中（伪熵线排除）、装裁错位读文件
偏移排除 ⇒ 主嫌=重定位表区未初始化（漏拷/短读/未清零）。v1.89.15 探针在
elf_load_interp 后倾倒 ld.so 0 号段尾部 RELR 表落盘字节（0xda8..0xdc0）与
DT_RELA.d_ptr（0x37ec8+8）、0x38e06 字节。文件基准（/tmp/ld_so_xhg）：
RELR@0xda8 = 0x36370 0x37d88 0x3fe001；d_ptr=0xd60；byte@0x38e06=0x00。
本跑 -m 1G（e26 惯例，B 区大内存；128M 首跑 firefox 死于 exit 127 到不了探针）。
验收参照：抓到 [interp] relr@0xda8 与 dynchk 两行即达标。
"""
import subprocess, time, sys, os
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

OS = '/root/workspace/projects/2977790/os'
os.chdir(OS)
SER = '/tmp/e26v_serial.log'
subprocess.run("pkill -f 'qemu-system-x86_64 -cp[u]'", shell=True)
time.sleep(2)
if os.path.exists(SER):
    os.remove(SER)
qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 1G -smp 1 '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-drive format=raw,file=boot/disk3.img '
        '-serial file:' + SER + ' -display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_m6b_exe26v.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
time.sleep(50)
m = Mon()
m.type('boot', delay=0.25)
time.sleep(45)
m.type('export DISPLAY=:0', delay=0.25)
time.sleep(3)
m.type('ffx --version', delay=0.25)

hit = ''
last_len = 0
stall_ticks = 0
for i in range(80):
    time.sleep(3)
    try:
        log = open(SER, 'rb').read().decode('utf-8', 'replace')
    except FileNotFoundError:
        log = ''
    if '[interp] dynchk' in log:
        hit = 'probe'
        time.sleep(15)          # 让 --version 路径走完，顺带看后续
        break
    if '[pf]' in log or 'PAGE FAULT' in log:
        hit = 'pf'
        break
    cur = len(log)
    if cur != last_len:
        last_len = cur
        stall_ticks = 0
    else:
        stall_ticks += 1
    if stall_ticks > 20:
        hit = 'stall'
        break

log = open(SER, 'rb').read().decode('utf-8', 'replace') if os.path.exists(SER) else ''
print('E26V RESULT hit=%s probe=%s pf=%s len=%d' %
      (hit, '[interp] dynchk' in log, '[pf]' in log, len(log)))
for line in log.splitlines():
    if line.startswith('[interp]') or line.startswith('[pf]') or '[exit] main' in line:
        print(line)

try:
    m.cmd('quit')
except Exception:
    pass
time.sleep(3)
print('M6B EXE26V DONE')
