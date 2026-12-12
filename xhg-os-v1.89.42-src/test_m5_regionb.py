#!/usr/bin/env python3
"""v1.79 M5 验收：用户区扩容手术（B 区 128MB~992MB，-m 1G 实测）。
动态 glibc 程序 mmap 400MB → 逐页校验 → malloc 8MB → fork 共享。"""
import subprocess, time, sys, os
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

OS = '/root/workspace/projects/2977790/os'
os.chdir(OS)

# 编译动态程序并烧到 144000（glibc_ffx 142000 尾后干净）
subprocess.run('gcc -no-pie -O2 app/m5_test.c -o app/m5_test', shell=True, check=True)
subprocess.run('dd if=app/m5_test of=boot/floppy.img bs=512 seek=144000 conv=notrunc status=none', shell=True, check=True)
print('burned m5_test at LBA 144000, size', os.path.getsize('app/m5_test'))

subprocess.run("pkill -f 'qemu-system-x86'", shell=True)
time.sleep(2)
qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 1G -smp 2 '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_m5.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
time.sleep(50)                 # 引导到桌面
m = Mon()
m.shot('m5_boot')
m.type('install 144000 m5', delay=0.25)
time.sleep(2)
m.shot('m5_installed')
m.type('m5', delay=0.25)
time.sleep(90)                 # 400MB 清零+写读，留足余量
m.shot('m5_result')
m.cmd('quit')
time.sleep(2)
print('M5 TEST DONE')
