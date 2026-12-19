#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""ff_extract.py — 从 disk3.img（ffstore/XHGFFS3）离线提取文件（宿主侧）

镜像布局（与 ff_pack.py / kernel/ffstore.c 对齐）：
  LBA 0      魔数 "XHGFFS3"（7B）+ u32 条目数（LE，紧跟魔数，非 8 字节对齐！）
  LBA 1..17  条目表：128 条 × 72B { char name[56]; u32 lba; u32 nsec; u32 size; u32 rsvd; }
  LBA 64 起  文件数据

用法：
  python3 ff_extract.py boot/disk3.img --list                # 列条目
  python3 ff_extract.py boot/disk3条.img libxul.so out/      # 按名提取（支持子串匹配）
"""
import struct, sys, os

def main():
    disk = sys.argv[1]
    with open(disk, "rb") as f:
        f.seek(0)
        magic = f.read(7)
        assert magic == b"XHGFFS3", magic
        n = struct.unpack("<I", f.read(4))[0]
        f.seek(512)
        ents = []
        for _ in range(n):
            raw = f.read(72)
            name = raw[:56].split(b"\0")[0].decode(errors="replace")
            lba, nsec, size, _ = struct.unpack("<IIII", raw[56:])
            ents.append((name, lba, nsec, size))
        if len(sys.argv) > 2 and sys.argv[2] == "--list":
            for i, (name, lba, nsec, size) in enumerate(ents):
                print(f"[{i:3d}] {name:48s} lba={lba:<9d} nsec={nsec:<9d} size={size}")
            return
        outdir = sys.argv[3] if len(sys.argv) > 3 else ".tmp/ff_out"
        os.makedirs(outdir, exist_ok=True)
        for name, lba, nsec, size in ents:
            if sys.argv[2] in name:
                f.seek(lba * 512)
                data = f.read(size)
                out = os.path.join(outdir, name.replace("/", "_"))
                open(out, "wb").write(data)
                print("EXTRACTED", out, size)

if __name__ == "__main__":
    main()
