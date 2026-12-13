#!/usr/bin/env python3
"""内核串口打印串 ↔ 判读脚本 契约对账（23:53 班落地，候选②机制化）。

背景：23:39 班瘦身诊断串时误改 [exit] main code=/[exec] ffload ok 判读
签名，首起批险些全批误判。本脚本把「改串前先 grep 签名表」的口头规矩
固化为一键检查：每条契约 = 判读脚本依赖的串口子串 + 它必须在内核源码
中存在。改任何 serial_puts 串后、起任何压测批前，先跑本脚本。

用法: python3 check_serial_contract.py
退出码: 0=契约完整；1=有签名缺失（禁止起批，先修复或同步改判读脚本）。
"""
import sys, glob, os

OS = os.path.dirname(os.path.abspath(__file__))
KERNEL = os.path.join(OS, 'kernel')

# (判读脚本, 依赖的串口子串, 内核源码中必须存在的字面串)
CONTRACT = [
    # --- stress_e26.py classify() 分桶签名 ---
    ('stress_e26.py', "'[exit] main code=0' → pass 桶", '[exit] main code='),
    ('stress_e26.py', "'code=127' → exit127 桶",       '[exit] main code='),
    ('stress_e26.py', "'[pf]' → pf 桶",                '[pf] '),
    ('stress_e26.py', "'PAGE FAULT' → pf 桶",          None),  # 运行时由 [pf] 覆盖，占位
    ('stress_e26.py', "'[exec] ffload ok' → loaded",   '[exec] ffload ok'),
    # --- classify_ff.py 行首签名 ---
    ('classify_ff.py', '"[pf] rip=" 行首',             '[pf] rip='),
    # v1.89.55：'[pf] regs2:' 与 '[pf]d ' 随 ld.so RELR 案专用倾倒整体退役
    # （判读脚本 classify_ff.py 已遗失，条目作废删除）。
    ('classify_ff.py', '"[exit] ... code=" 正则',      '[exit] main code='),
    ('classify_ff.py', '"[elfsl] t<N>" 行首',          '[elfsl] t'),
    # --- 停滞族对账 token（23:39 班口径，勿改名） ---
    ('人工对账', '[fw] WAIT 挂号',    '[fw] t='),
    ('人工对账', '[fk] WAKE 留痕',    '[fk] t='),
    ('人工对账', '[pw+] 落账',        '[pw+] slot='),
    ('人工对账', '[pwx] 销账',        '[pwx] task='),
    ('人工对账', '[wake] 当面唤醒',   '[wake] task='),
    ('人工对账', '[blk] 挂牌睡',      '[blk] task='),
    ('人工对账', '[hb] 心跳',         '[hb] t='),
    # --- v1.89.28 三探针（00:23 班落码，勿改名） ---
    ('人工对账', '[rp] 收尸留痕',     '[rp] i='),
    ('人工对账', '[sv] 饿死告警',     '[sv] i='),
    ('人工对账', '[sa] 收养探针',     '[sa] i='),
    # --- v1.89.55 崩场验尸（14:23 班落码，勿改名） ---
    ('人工对账', '[fx] 崩场验尸现场', '[fx] t='),
]

def main():
    blob = ''
    for f in glob.glob(os.path.join(KERNEL, '*.c')) + glob.glob(os.path.join(KERNEL, '*.h')):
        blob += open(f, errors='replace').read()
    missing = []
    for script, desc, needle in CONTRACT:
        if needle is None:
            continue
        # 契约串本身含方括号，按字面查；源码中串以 \" 包裹，直接子串匹配即可
        if needle not in blob:
            missing.append((script, desc, needle))
    if missing:
        print('契约缺失（禁止起批）：')
        for script, desc, needle in missing:
            print(f'  [{script}] {desc} —— 源码中找不到字面串 {needle!r}')
        print('修复：回退内核串，或同步修订对应判读脚本后更新本表。')
        return 1
    print(f'契约完整：{len([c for c in CONTRACT if c[2]])} 条签名全部在位，可起批。')
    return 0

if __name__ == '__main__':
    sys.exit(main())
