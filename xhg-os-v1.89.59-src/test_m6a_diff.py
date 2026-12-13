#!/usr/bin/env python3
"""M6a 鉴别诊断：ffxtest（ata3 多扇区读 disk3 小文件）vs ffx。
若 ffxtest 也无输出 → ata3 多扇区路径嫌疑坐实；若 ffxtest 正常 → 问题在装载/依赖链。"""
import subprocess, time, sys, os
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

OS = '/root/workspace/projects/2977790/os'
os.chdir(OS)
subprocess.run("pkill -f 'qemu-system-x86'", shell=True)
time.sleep(2)
qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 1G -smp 2 '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-drive format=raw,file=boot/disk3.img '
        '-display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_m6a_diff.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
time.sleep(50)
m = Mon()
m.type('boot', delay=0.25)
time.sleep(45)
m.shot('diff_desktop')
# ① ffxtest：ata3 多扇区读 disk3 鉴别
m.type('ffxtest', delay=0.25)
time.sleep(8)
m.shot('diff_ffxtest_08s')
time.sleep(30)
m.shot('diff_ffxtest_40s')
time.sleep(60)
m.shot('diff_ffxtest_100s')
# ② ffx：输入回显即时确认
m.type('ffx', delay=0.25)
time.sleep(6)
m.shot('diff_ffx_06s')
time.sleep(60)
m.shot('diff_ffx_66s')
time.sleep(120)
m.shot('diff_ffx_186s')
m.cmd('quit')
time.sleep(2)
print('M6A DIFF DONE')
