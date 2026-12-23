#!/usr/bin/env python3
"""e26 压力批次（12-09 06:23 班）：参数化复跑 GUI 场景，聚合间歇 bug 频率。
背景：exit 127 已定案为版本无关间歇老 bug（e26o 垃圾路径串），单轮通过/失败
不足为凭。本脚本跑 N 轮同场景，逐轮判类：pass / exit127 / pf / stall / killed。
用法：python3 stress_e26.py <smp> <rounds>
隔离：镜像用 /tmp/ab_img 私有副本，监视器 /tmp/qmon_ab，串口 /tmp/ab_rN.log。
不 pkill 共享 QEMU；被外部 pkill 的轮次记 killed。
"""
import subprocess, time, sys, os, shutil

OS = '/root/workspace/projects/2977790/os'
IMG = '/tmp/ab_img'
SMP = sys.argv[1] if len(sys.argv) > 1 else '2'
ROUNDS = int(sys.argv[2]) if len(sys.argv) > 2 else 3
# 内存工况（12-09 13:33 班裁定，见 qguard.py 与 debug-notes v1.89.15）：
# 火狐压测必须 -m 1G——B 区（库/堆）v1.79 起只在 1G 及以上启用，128M 下
# ld.so 装第一个库即 exit127（128M 复跑 2/2 实测），走不到 GUI 场景。
# 128M 铁律只管内核调试；此前本脚本写死 1G 是正确工况，不是超配。
MEM = '1G'
assert MEM == '1G', f'火狐压测内存工况被改: {MEM}'
sys.path.insert(0, OS)
from qmon import Mon

os.chdir(OS)
# 一次性私有镜像副本（含磁盘写隔离）
os.makedirs(IMG, exist_ok=True)
for f in ('floppy.img', 'disk2.img', 'disk3.img'):
    dst = f'{IMG}/{f}'
    if not os.path.exists(dst):
        shutil.copy2(f'boot/{f}', dst)

def classify(path):
    try:
        log = open(path, 'rb').read().decode('utf-8', 'replace')
    except FileNotFoundError:
        return 'nolog', '', 0
    # 12-16 20:23 班：风暴基线波不再计 pf（钥匙⑲统一口径）。风暴 2 波/轮
    # 同型稳定（rip=0x820497 cr2=0xbb89eb79e7eed236 + rip=0x4023c70
    # cr2=0x00002ee27adea9f8，与 r18983sm/r18984a/b 逐位一致），pf_stub 全部
    # 接住、心跳继续跑满窗=常态表现；旧写法首轮 [pf] 即收轮记 pf，批永远
    # 出不了 pass/exit127 频次。已知波型剔除后只对未知 PF 记 pf，风暴数单列。
    storm = (log.count('rip=0000000000820497')
             + log.count('rip=0000000004023c70'))
    for rip in ('rip=0000000000820497', 'rip=0000000004023c70'):
        log = log.replace(f'[pf] {rip}', '')
    # v1.89.19 修判停（12-09 18:23 班）：补成功签名——17:31 用户场圆桌实锤
    # v1.89.18 验证批 r2 完整全绿（六库全装+[exit] main code=0）被误判 stall，
    # 因 classify 从未认过成功退出。pass 优先级最高，先于 127/pf。
    if '[exit] main code=0' in log:
        return 'pass', log, storm
    if 'code=127' in log:
        return 'exit127', log, storm
    if '[pf]' in log or 'PAGE FAULT' in log:
        return 'pf', log, storm
    if '[exec] ffload ok' in log:
        return 'loaded', log, storm   # exec 链通但未到判定终点
    return 'stall', log, storm

results = []
for r in range(1, ROUNDS + 1):
    ser = f'/tmp/ab_r{r}_smp{SMP}.log'
    mon_sock = f'/tmp/qmon_ab_{r}'
    for p in (ser, mon_sock):
        if os.path.exists(p):
            os.remove(p)
    # 12-16 20:23 班：每轮前重刷镜像。guest 跑完会把 floppy 写成确定性变异
    # （b03e05e3→399eb066，与 12-09 陈旧副本同值），脏镜像下次引导 0B 挂死
    # （本班实测：r1 正常收官后 r2/r3 双 0B）。旧写法只在批开始拷一次，
    # 「磁盘写隔离」意图在多轮下失效。
    for f in ('floppy.img', 'disk2.img', 'disk3.img'):
        shutil.copy2(f'boot/{f}', f'{IMG}/{f}')
    qcmd = (f'/usr/bin/qemu-system-x86_64 -cpu core2duo -m {MEM} -smp {SMP} '
            f'-drive format=raw,file={IMG}/floppy.img '
            f'-drive format=raw,file={IMG}/disk2.img '
            f'-drive format=raw,file={IMG}/disk3.img '
            f'-serial file:{ser} -display none '
            f'-monitor unix:{mon_sock},server,nowait '
            f'> /tmp/ab_r{r}_qemu.log 2>&1 &')
    subprocess.run(qcmd, shell=True, cwd=OS)
    time.sleep(50)
    try:
        m = Mon(unix=mon_sock)
        m.type('boot', delay=0.25)
        time.sleep(45)
        m.type('export DISPLAY=:0', delay=0.25)
        time.sleep(3)
        m.type('ffx -no-remote', delay=0.25)
    except Exception as e:
        results.append((r, 'monfail', str(e), 0))
        continue
    verdict = 'stall'
    last = 0
    idle = 0
    # 12-16 20:23 班：观察窗 300s→900s。现版本场景收官要 484~819s
    # （r18984a t=484s、r18984b t=819s），300s 窗永远看不到 [exit] main code=0，
    # pass/exit127 频次无从谈起。
    for i in range(300):   # 最多 900s 观察窗
        time.sleep(3)
        v, log, storm = classify(ser)
        cur = len(log)
        if v in ('pass', 'exit127', 'pf'):
            verdict = v
            break
        if v == 'loaded' and cur == last:
            idle += 1
            if idle > 20:   # loaded 后 60s 无新帧=停滞
                verdict = 'stall_after_load'
                break
        else:
            idle = 0
        last = cur
    # 收尸：quit 监视器。pkill 用轮次专属模式（ab_r{r}_smp 只匹配本轮串口
    # 参数，匹配不到下一轮 qemu）；旧写法 pkill -f 'ab_img' 会先杀中自己的
    # sh -c 包装令 subprocess.run 提前返回，孤儿 pkill 扫到下一轮刚 spawn 的
    # qemu 一并误杀（12-16 18:23 班实测 r2/r3/r4 被 729438/730847 等误杀记 0B stall）。
    try:
        m.type('quit', delay=0.2)
    except Exception:
        subprocess.run(f"pkill -f 'ab_r{r}_smp'", shell=True)
    time.sleep(3)
    subprocess.run(f"pkill -f 'ab_r{r}_smp'", shell=True)
    time.sleep(2)
    v2, log, storm = classify(ser)
    if verdict == 'stall' and v2 in ('exit127', 'pf', 'loaded'):
        verdict = v2 if v2 != 'loaded' else 'stall_after_load'
    results.append((r, verdict, f'{len(log)}B', storm))
    print(f'round {r}: {verdict} ({len(log)}B, storm={storm})', flush=True)

print('==== summary ====')
from collections import Counter
c = Counter(v for _, v, _, _ in results)
print(f'smp={SMP} rounds={ROUNDS}: ' + ', '.join(f'{k}x{v}' for k, v in sorted(c.items())))
for r, v, sz, storm in results:
    print(f'  r{r}: {v} {sz} storm={storm}')
