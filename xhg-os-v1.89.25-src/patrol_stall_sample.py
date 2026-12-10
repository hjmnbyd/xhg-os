#!/usr/bin/env python3
"""14:53巡查分身：停滞场景 cont/stop 连续采样抓子任务 RIP（v1.89.16 交接首选实验）。
只读诊断：不改源码、不重建镜像；复用 /tmp/ab_img 私有副本与 qmon.Mon。
工况按 13:33 裁定：火狐压测 -m 1G（qguard 口径）。监视器 /tmp/qmon_ab_p。
流程：起 QEMU→boot→ffx→等停滞（串口 45s 静止且无 exit127/pf）→
14 轮 stop→info registers 抓 RIP→cont→汇总落 /tmp/patrol153_sampling.txt。
"""
import subprocess, time, re, os, sys

OS = '/root/workspace/projects/2977790/os'
IMG = '/tmp/ab_img'
MEM = '1G'          # 火狐压测唯一合法工况（13:33 班裁定）
SMP = '2'
SER = '/tmp/ab_patrol_153.log'
MON = '/tmp/qmon_ab_p'
OUT = '/tmp/patrol153_sampling.txt'

sys.path.insert(0, OS)
from qmon import Mon

def classify():
    try:
        log = open(SER, 'rb').read().decode('utf-8', 'replace')
    except FileNotFoundError:
        return 'nolog', '', 0
    if 'code=127' in log:
        return 'exit127', log, len(log)
    if '[pf]' in log or 'PAGE FAULT' in log:
        return 'pf', log, len(log)
    return 'run', log, len(log)

for p in (SER, MON, OUT):
    if os.path.exists(p):
        os.remove(p)

qcmd = (f'/usr/bin/qemu-system-x86_64 -cpu core2duo -m {MEM} -smp {SMP} '
        f'-drive format=raw,file={IMG}/floppy.img '
        f'-drive format=raw,file={IMG}/disk2.img '
        f'-drive format=raw,file={IMG}/disk3.img '
        f'-serial file:{SER} -display none '
        f'-monitor unix:{MON},server,nowait '
        f'> /tmp/ab_patrol_153_qemu.log 2>&1 &')
subprocess.run(qcmd, shell=True, cwd=OS)
res = [f'== patrol 15:53 stall-sampling probe (smp={SMP}, {MEM}) ==']
try:
    time.sleep(50)
    m = Mon(unix=MON)
    m.type('boot', delay=0.25)
    time.sleep(45)
    m.type('export DISPLAY=:0', delay=0.25)
    time.sleep(3)
    m.type('ffx -no-remote', delay=0.25)

    verdict = 'run'
    last = 0
    quiet = 0
    rips = []
    for i in range(80):            # 最多 240s 观察窗
        time.sleep(3)
        v, log, n = classify()
        if v in ('exit127', 'pf'):
            verdict = v
            break
        if n == last:
            quiet += 1
            if quiet >= 15 and n > 0:   # 45s 静止且已有输出 → 判停滞
                verdict = 'stall'
                break
        else:
            quiet = 0
            last = n

    res.append(f'verdict={verdict} serial_len={last}')
    if verdict == 'stall':
        for k in range(14):
            try:
                m.cmd('stop')
                time.sleep(0.4)
                out = m.cmd('info registers').decode('utf-8', 'replace')
                mm = re.search(r'RIP=([0-9a-fA-F]+)', out)
                rip = mm.group(1) if mm else '?'
                rips.append(rip)
                res.append(f'sample{k+1}: RIP=0x{rip}')
                m.cmd('cont')
                time.sleep(1.6)
            except Exception as e:
                res.append(f'sample{k+1}: monfail {e}')
                break
        from collections import Counter
        res.append('RIP histogram: ' + ', '.join(f'0x{r}x{c}' for r, c in Counter(rips).most_common()))
        # 停滞现场再补一发串口尾段
        tail = open(SER, 'rb').read().decode('utf-8', 'replace')[-600:]
        res.append('--- serial tail ---\n' + tail)
    elif verdict in ('exit127', 'pf'):
        res.append('非停滞表型，采样跳过；串口尾段：')
        res.append(open(SER, 'rb').read().decode('utf-8', 'replace')[-400:])
    else:
        res.append('240s 内无停滞无退场，场景未成型')
    try:
        m.cmd('quit')
    except Exception:
        pass
except Exception as e:
    res.append(f'probe fail: {e!r}')
    subprocess.run("pkill -f 'qmon_ab_p' ; true", shell=True)

text = '\n'.join(res)
open(OUT, 'w').write(text)
print(text)
