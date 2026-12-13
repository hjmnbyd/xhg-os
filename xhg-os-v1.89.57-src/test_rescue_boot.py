#!/usr/bin/env python3
"""救援 boot 修复实测：预置账本 fail_count=1 → 10 秒倒计时按 R 进救援台
→ 敲 boot（新版：销账+硬复位）→ 应重启走正常引导直达桌面。
旧版此处卡死在 jmp 0x4000000（救援路径没拷内核没挂细页表）。"""
import subprocess, time, sys, struct, shutil
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

IMG = '/root/workspace/projects/2977790/os/boot/floppy.img'
shutil.copy(IMG, IMG + '.bak')

# 预置账本：LBA 450，+0 magic 0x58475358，+4 fail_count=1
with open(IMG, 'r+b') as f:
    f.seek(450 * 512)
    f.write(struct.pack('<II', 0x58475358, 1))
print('ledger patched: fail_count=1')

subprocess.run("pkill -f '^/usr/bin/qemu-system'", shell=True)
time.sleep(2)
qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 128M -smp 2 '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_rescue.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd='/root/workspace/projects/2977790/os')
time.sleep(5)
m = Mon()
m.cmd('sendkey r')        # 10 秒倒计时窗内按 R 进救援
time.sleep(3)
m.shot('rescue_menu')
m.type('boot', delay=0.3)  # 新版 boot：销账+硬复位
time.sleep(45)             # 复位后正常引导到桌面
m.shot('rescue_boot1')
time.sleep(15)
m.shot('rescue_boot2')
m.cmd('quit')
time.sleep(2)

# 验账：内核健康开机应已把 fail_count 销为 0
with open(IMG, 'rb') as f:
    f.seek(450 * 512 + 4)
    fc = struct.unpack('<I', f.read(4))[0]
print('fail_count after boot:', fc)
print('RESCUE BOOT DONE')
