#!/usr/bin/env python3
"""v1.8 中文字库生成器（重写版）
从 shell.c 扫描 CJK 字符 -> Noto Sans CJK SC 渲染 -> 12x13 点阵 ->
12 位左对齐打包成每行 2 字节 -> 生成 kernel/font_cn.c -> 自动对拍验证。
"""
import re
from PIL import Image, ImageFont, ImageDraw

FONT_PATH = '/usr/share/fonts/noto-cjk-sc/NotoSansCJKsc-Regular.otf'
GW, GH = 12, 13          # 网格 12 宽 x 13 高
THR = 96                 # 墨迹阈值

def scan_chars():
    chars = set()
    for fn in ('kernel/shell.c', 'kernel/ime.c', 'kernel/desktop.c', 'kernel/localai.c', 'kernel/shstk.c', 'kernel/smp.c', 'kernel/sched.c'):
        src = open(fn, encoding='utf-8').read()
        for s in re.findall(r'"((?:[^"\\]|\\.)*)"', src):
            for ch in s:
                if '\u4e00' <= ch <= '\u9fff' or ch in '，。：；！？（）、「」':
                    chars.add(ch)
    chars.add('\u3000')  # 全角空格占位
    return sorted(chars, key=ord)

def render_grid(ch):
    """渲染一个字，返回 13 行 x 12 列的 0/1 网格；放不下降字号重试。"""
    for size in (11, 10, 9):
        font = ImageFont.truetype(FONT_PATH, size)
        img = Image.new('L', (32, 32), 0)
        d = ImageDraw.Draw(img)
        d.text((8, 4), ch, fill=255, font=font)
        bb = img.getbbox()
        if bb is None:
            continue
        w, h = bb[2] - bb[0], bb[3] - bb[1]
        if w > GW or h > GH:
            continue
        grid = [[0] * GW for _ in range(GH)]
        x0 = (GW - w) // 2
        y0 = (GH - h) // 2
        for r in range(h):
            for c in range(w):
                if img.getpixel((bb[0] + c, bb[1] + r)) > THR:
                    grid[y0 + r][x0 + c] = 1
        return grid, size
    raise RuntimeError('字放不进 %dx%d: %s' % (GW, GH, ch))

def pack(grid):
    """每行 12 位：col c 存在 16 位值的 bit(11-c)（bit11=最左列）。
    v=(b0<<8)|b1，与 console.c draw_hanzi 的 (bits>>(11-c))&1 完全一致。"""
    rows = []
    for r in range(GH):
        v = 0
        for c in range(GW):
            v |= grid[r][c] << (11 - c)
        rows.append((v >> 8, v & 0xFF))
    return rows

def unpack(rows):
    grid = []
    for b0, b1 in rows:
        v = (b0 << 8) | b1
        grid.append([(v >> (11 - c)) & 1 for c in range(GW)])
    return grid

def main():
    chars = scan_chars()
    entries = []
    for ch in chars:
        cp = ord(ch)
        if cp == 0x3000:
            entries.append((cp, [[0] * GW for _ in range(GH)], 11))
            continue
        grid, size = render_grid(ch)
        entries.append((cp, grid, size))

    # ---- 打包后立即对拍：解包必须与原网格一致 ----
    for cp, grid, _ in entries:
        assert unpack(pack(grid)) == grid, '打包对拍失败: %s' % hex(cp)

    # ---- 生成 font_cn.c ----
    lines = []
    lines.append('/* ============================================================')
    lines.append(' * MiniOS v1.8 — 中文子集字库（12x13 点阵，Noto Sans CJK SC）')
    lines.append(' * 由 gen_font.py 从 shell.c 扫描生成，勿手改。')
    lines.append(' * 每字 13 行 x 2 字节（12 位，bit11=最左列），查表见 cn_font_find。')
    lines.append(' * ============================================================ */')
    lines.append('typedef struct { unsigned int cp; unsigned char bits[13*2]; } cn_glyph_t;')
    lines.append('const cn_glyph_t cn_font[] = {')
    for cp, grid, _ in entries:
        rows = pack(grid)
        data = ','.join('0x%02X' % b for pair in rows for b in pair)
        note = '' if cp == 0x3000 else chr(cp)
        lines.append('    {0x%04X, {%s}},  /* %s */' % (cp, data, note))
    lines.append('};')
    lines.append('')
    lines.append('int cn_font_find(unsigned int cp) {')
    lines.append('    for (int i = 0; i < %d; i++)' % len(entries))
    lines.append('        if (cn_font[i].cp == cp) return i;')
    lines.append('    return -1;')
    lines.append('}')
    open('kernel/font_cn.c', 'w', encoding='utf-8').write('\n'.join(lines) + '\n')

    # ---- 生成对拍图：每字 上=PIL期望 下=点阵还原 ----
    cols = 16
    n = len(entries)
    rows_n = (n + cols - 1) // cols
    cell = 15
    cmp_img = Image.new('L', (cols * GW * 2, rows_n * cell * 2 + 40), 0)
    from PIL import ImageDraw as ID
    dd = ID.Draw(cmp_img)
    font_s = ImageFont.truetype(FONT_PATH, 11)
    for i, (cp, grid, _) in enumerate(entries):
        gx, gy = (i % cols) * GW * 2, (i // cols) * cell * 2
        if cp != 0x3000:
            dd.text((gx, gy), chr(cp), fill=255, font=font_s)  # 期望
        for r in range(GH):
            for c in range(GW):
                if grid[r][c]:
                    dd.point((gx + c * 2, gy + 15 + r * 2), fill=255)  # 还原
    cmp_img.save('/root/workspace/29d6d5b8-831e-4168-9015-ef2991d84c44/.tmp/font_check2.png')

    print('生成 %d 字，对拍通过 -> kernel/font_cn.c' % len(entries))

if __name__ == '__main__':
    main()
