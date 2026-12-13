#!/usr/bin/env python3
"""v1.68 验收辅助：在已打开的终端里执行命令并截图"""
import sys, time
sys.path.insert(0, '.')
from qmon import Mon

TMP = '/root/workspace/29d6d5b8-831e-4168-9015-ef2991d84c44/.tmp'

m = Mon()
time.sleep(0.3)

cmd = sys.argv[1]
name = sys.argv[2] if len(sys.argv) > 2 else 't168_shot'
wait = float(sys.argv[3]) if len(sys.argv) > 3 else 3.0

m.type(cmd)
time.sleep(wait)
m.cmd(f'screendump {TMP}/{name}.ppm')
time.sleep(0.7)
m.s.close()
print('done')
