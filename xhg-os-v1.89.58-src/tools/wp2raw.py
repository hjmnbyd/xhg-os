#!/usr/bin/env python3
"""wp2raw.py — 把任意图片转成 XHG OS 壁纸 raw（960x540，8位调色板）
用法: python3 wp2raw.py <输入图> <输出.raw>
量化: 5x5x5 色立方，档位 {0,64,128,191,255}，色号 = 100 + r*25 + g*5 + b
     与 kernel/gfx.c gfx_init 100~224 号逻辑色一一对应。
"""
import sys
from PIL import Image

W, H = 960, 540
LEVELS = [0, 64, 128, 191, 255]
IDX = {v: k for k, v in enumerate(LEVELS)}

def nearest(v):
    return min(LEVELS, key=lambda l: abs(l - v))

def main():
    if len(sys.argv) != 3:
        print(__doc__); sys.exit(1)
    src, dst = sys.argv[1], sys.argv[2]
    im = Image.open(src).convert("RGB")
    im = im.resize((W, H), Image.LANCZOS)
    px = im.load()
    out = bytearray(W * H)
    i = 0
    for y in range(H):
        for x in range(W):
            r, g, b = px[x, y]
            out[i] = 100 + IDX[nearest(r)] * 25 + IDX[nearest(g)] * 5 + IDX[nearest(b)]
            i += 1
    with open(dst, "wb") as f:
        f.write(bytes(out))
    print(f"{dst}: {len(out)} bytes ({W}x{H}, 8-bit pal)")

if __name__ == "__main__":
    main()
