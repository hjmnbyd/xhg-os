#!/usr/bin/env python3
"""M6b e26v（12-09 大肥鱼 12-16 班）：v1.89.15 探针判读——spawn 子进程时倾倒
ld.so RELR 表与 DT_RELA.d_ptr，对照 /tmp/ld_so_xhg 文件基准
（RELR@0xda8 = 0x36370 0x37d88 0x3fe001；DT_RELA.d_ptr=0xd60），
判「重定位表区未初始化」主嫌：探针脏→装载本身错（elf_load_interp/ffstore_read）；
探针干净→垃圾在主程序段（exec-split arena 脏页/短读）。
注意：firefox-bin 本体走 shell 直启老路无探针，探针只在 proc_do_exec 的
/ffx/ ffstore 分支（glxtest / plugin-container 等 spawn 子进程）。
必须 -m 1G（e26 系列 B 区大内存；128M 下 firefox 死于 exit 127 到不了探针）。
验收参照：抓到 [interp] 两行或 [pf] cr2= 即达标。
"""
import subprocess, time, sys, os
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

OS = '/root/workspace/projects/2977790/os'
os.chdir(OS)
SER = '/tmp/e26v_serial.log'
REG = '/tmp/e26v_regs.txt'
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

# ---- 第一关：ffx --version 回归 ----
m.type('export DISPLAY=:0', delay=0.25)
time.sleep(3)
m.type('ffx --version', delay=0.25)
time.sleep(40)
m.shot('e26v_version')

# ---- 第二关：GUI 起飞，等探针/pf/停滞 ----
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
    if '[interp] dynchk' in log:
        hit = hit or 'probe'
        time.sleep(15)          # 探针出现后再收 15s 尾巴
        break
    if '[pf]' in log or 'PAGE FAULT' in log:
        hit = 'pf'
        time.sleep(5)
        try:
            m.shot('e26v_pf_dump')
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
        hit = hit or 'stall'
        try:
            with open(REG, 'w') as f:
                f.write(m.cmd('info registers').decode('utf-8', 'replace'))
            m.shot('e26v_stall')
        except Exception:
            pass
        break
    if i % 10 == 0:
        try:
            m.shot(f'e26v_gui_{i*3:03d}s')
        except Exception:
            hit = hit or 'mondead'
            break

log = open(SER, 'rb').read().decode('utf-8', 'replace') if os.path.exists(SER) else ''
probe_lines = [l for l in log.splitlines() if '[interp]' in l]
print('E26V RESULT hit=%s probe=%s pf=%s len=%d' %
      (hit, '[interp] dynchk' in log, '[pf]' in log, len(log)))
for l in probe_lines:
    print(l)
for l in log.splitlines():
    if '[pf]' in l or '[exit] main' in l:
        print(l)

try:
    m.cmd('quit')
except Exception:
    pass
time.sleep(3)
print('M6B EXE26V DONE')
