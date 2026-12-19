#!/usr/bin/env python3
"""v1.91 SMEP/SMAP 四工况自测（00:23 班）：plain/+smep/+smap/双开，各 100s。"""
import subprocess, time, socket, os, sys

OS = '/root/workspace/projects/2977790/os'
os.chdir(OS)
CPUS = ['core2duo', 'core2duo,+smep', 'core2duo,+smap', 'core2duo,+smep,+smap']

def mon_type(sock_path, cmd, delay=0.3):
    s = socket.socket(socket.AF_UNIX)
    s.connect(sock_path)
    s.sendall((cmd + '\n').encode())
    time.sleep(delay)
    try:
        s.recv(4096)
    except Exception:
        pass
    s.close()

for cpu in CPUS:
    tag = cpu.replace(',', '_')
    ser = f'/tmp/v91b/{tag}.log'
    msock = f'/tmp/v91b/{tag}.sock'
    for p in (ser, msock):
        if os.path.exists(p):
            os.remove(p)
    qcmd = (f'/usr/bin/qemu-system-x86_64 -cpu {cpu} -m 128M -smp 2 '
            f'-icount shift=10,sleep=on '
            f'-drive format=raw,file=boot/floppy.img '
            f'-drive format=raw,file=boot/disk2.img '
            f'-drive format=raw,file=boot/disk3.img '
            f'-serial file:{ser} -display none -nic none '
            f'-monitor unix:{msock},server,nowait '
            f'> /tmp/v91b/{tag}_qemu.log 2>&1 &')
    subprocess.run(qcmd, shell=True, cwd=OS)
    time.sleep(50)
    try:
        mon_type(msock, 'boot')
    except Exception as e:
        print(f'{cpu}: mon fail {e}', flush=True)
    time.sleep(45)
    subprocess.run("pkill -f 'v91b/.*sock'", shell=True)
    time.sleep(2)
    try:
        log = open(ser, 'rb').read().decode('utf-8', 'replace')
    except FileNotFoundError:
        log = ''
    marks = [l for l in log.splitlines() if ('[v91]' in l or '[smep]' in l
             or '[smap]' in l)]
    hb = 'heartbeat-ok' if '[hb] t=2s' in log else 'no-heartbeat'
    print(f'== {cpu}: {len(log)}B {hb} | {" ; ".join(marks[:10])}', flush=True)

subprocess.run("pkill -f 'qemu-sys[x]tem'", shell=True)
print('ALLDONE', flush=True)
