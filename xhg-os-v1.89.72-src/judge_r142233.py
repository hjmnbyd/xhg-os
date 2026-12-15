#!/usr/bin/env python3
"""r142233 批判读小工具：统计各轮 reset_ctx 尺寸与串口标记（绕 Bash 校验器误判）。"""
import re, sys, glob, os

LOG = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'ff_case_logs')
MARKS = ['[fx]', '[kn]', '[csp]', '[pw4]', '[rp]', '[nest]', 'PAGE FAULT', '[sv]']

for f in sorted(glob.glob(os.path.join(LOG, 'hunt1G_r142233_*_reset_ctx.log'))):
    rnd = re.search(r'_([0-9]+)_reset_ctx', f).group(1)
    size = os.path.getsize(f)
    verdict = '崩' if size > 3000 else '净'
    ser = f.replace('_reset_ctx.log', '_serial.log')
    counts = {}
    tail = []
    if os.path.exists(ser):
        data = open(ser, errors='replace').read()
        for m in MARKS:
            c = len(re.findall(re.escape(m), data))
            if c:
                counts[m] = c
        tail = [l[:150] for l in data.splitlines()[-6:]]
    print(f'== r{rnd}: reset_ctx={size}B -> {verdict}  marks={counts}')
    for l in tail:
        print('   ', l)
