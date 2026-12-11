#!/usr/bin/env python3
"""山⑤巡查接手：links 图形版抓真网页（QEMU slirp → 宿主 http.server）
前置：glibc_net 已验证 socket→connect(10.0.2.2:8000)→GET 链路（v1.21 起）。
本测验证 links 本体（getaddrinfo 数字 IP + 读 socket + 渲染）能否吃上真网。
"""
import subprocess, time, sys, os, shutil
sys.path.insert(0, '/root/workspace/projects/2977790/os')
from qmon import Mon

WWW = '/tmp/www80'
os.makedirs(WWW, exist_ok=True)
with open(WWW + '/index.html', 'w') as f:
    f.write('<html><head><title>net ok</title></head><body bgcolor="#204080" text="#ffffff">'
            '<h1>XHG OS net test</h1><p>fetched by links 2.29 over slirp</p>'
            '<p>timestamp 0800-mark</p></body></html>')

subprocess.run("pkill -f '^/usr/bin/qemu-system'", shell=True)
subprocess.run("pkill -f 'http.server 8000'", shell=True)
time.sleep(2)
subprocess.Popen('cd %s && exec python3 -m http.server 8000 > /tmp/www80.log 2>&1' % WWW, shell=True)
time.sleep(1)
qcmd = ('/usr/bin/qemu-system-x86_64 -cpu core2duo -m 128M -smp 2 '
        '-drive format=raw,file=boot/floppy.img '
        '-drive format=raw,file=boot/disk2.img '
        '-netdev user,id=n0 -device e1000,netdev=n0,romfile= '
        '-display none -monitor unix:/tmp/qmon2,server,nowait '
        '> /tmp/qemu_lgnet.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd='/root/workspace/projects/2977790/os')
time.sleep(5)
m = Mon()
time.sleep(33)                      # 到 rescue 或 shell（pkill 强杀会留失败计数进 rescue）
m.shot('lg_net_boot')
m.type('clear', delay=0.12)         # 清失败计数（rescue 下；shell 下未知命令无害）
time.sleep(2)
m.type('boot', delay=0.12)          # rescue 下正常启动；shell 下无害
time.sleep(40)                      # 等正常开机到桌面/shell
m.shot('lg_net_shell')
m.type('links -g http://10.0.2.2:8000/', delay=0.12)
time.sleep(20)                      # 连接+拉取+渲染
m.shot('lg_net1')
time.sleep(10)
m.shot('lg_net2')
m.cmd('quit')
time.sleep(2)
subprocess.run("pkill -f 'http.server 8000'", shell=True)
print('TEST DONE')
