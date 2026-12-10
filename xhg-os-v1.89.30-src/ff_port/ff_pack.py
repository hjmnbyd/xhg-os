#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""ff_pack.py — 火狐文件仓（disk3）打包工具（宿主侧）

镜像布局（与内核 kernel/ffstore.c 严格对齐）：
  LBA 0      魔数 "XHGFFS3" + u32 条目数（LE）
  LBA 1..17  条目表：128 条 × 72 字节
             { char name[56]; u32 lba; u32 nsec; u32 size; u32 reserved; }
  LBA 64 起  文件数据，每文件连续扇区，扇区对齐

用法：
  python3 ff_pack.py boot/disk3.img name=hostpath [name=hostpath ...]
  python3 ff_pack.py boot/disk3.img --list manifest.txt
manifest 每行一条：name=hostpath（# 开头为注释）

名字是仓内相对路径（不含 /ffx/ 前缀），如：
  firefox-bin
  lib64/ld-linux-x86-64.so.2
  lib/libgtk-3.so.0
"""
import struct
import sys
import os

MAGIC = b"XHGFFS3"
LBA_TAB = 0
LBA_ENT = 1
NENT = 128
ENT_SEC = 18          # 128*72 = 9216B = 18 扇区
LBA_DATA = 64
ENT_FMT = "<56sIIII"  # name[56] lba nsec size reserved
ENT_SZ = struct.calcsize(ENT_FMT)
assert ENT_SZ == 72, ENT_SZ


def pack(disk_path, items):
    """items: [(name, hostpath)] 按给定顺序打包"""
    if len(items) > NENT:
        sys.exit(f"条目数 {len(items)} 超过表容量 {NENT}")
    for name, _ in items:
        if not name or len(name.encode()) > 55:
            sys.exit(f"名字过长或为空（<56 字节）：{name!r}")

    with open(disk_path, "r+b") as f:
        # 表头：魔数 + 条目数
        f.seek(LBA_TAB * 512)
        f.write(MAGIC)
        f.write(struct.pack("<I", len(items)))
        f.write(b"\0" * (512 - 8))

        lba = LBA_DATA
        ents = []
        for i, (name, hostpath) in enumerate(items):
            with open(hostpath, "rb") as hf:
                data = hf.read()
            size = len(data)
            nsec = (size + 511) // 512
            f.seek(lba * 512)
            f.write(data)
            pad = nsec * 512 - size
            if pad:
                f.write(b"\0" * pad)
            ents.append((name, lba, nsec, size))
            print(f"  [{i:3d}] {name:44s} lba={lba:<9d} nsec={nsec:<8d} size={size}")
            lba += nsec

        # 条目表
        f.seek(LBA_ENT * 512)
        blob = b""
        for name, elba, nsec, size in ents:
            blob += struct.pack(ENT_FMT, name.encode(), elba, nsec, size, 0)
        blob += b"\0" * ((NENT - len(ents)) * ENT_SZ)
        assert len(blob) == ENT_SEC * 512
        f.write(blob)

    print(f"打包完成：{len(items)} 个文件，数据区尾 LBA {lba}"
          f"（{(lba + 1) // 2 / 1024:.1f} MB / 512 MB 盘）")


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        sys.exit(1)
    disk = sys.argv[1]
    items = []
    args = sys.argv[2:]
    if args[0] == "--list":
        with open(args[1]) as mf:
            for line in mf:
                line = line.strip()
                if not line or line.startswith("#"):
                    continue
                items.append(line.split("=", 1))
    else:
        for a in args:
            items.append(a.split("=", 1))
    for name, path in items:
        if not os.path.isfile(path):
            sys.exit(f"找不到宿主文件：{path}")
    pack(disk, items)


if __name__ == "__main__":
    main()
