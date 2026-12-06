# -*- coding: utf-8 -*-
# 离线把文件写进 XHG OS 软盘镜像的 MFS（布局照抄 kernel/mfs.c）
# 用法: python3 mfs_put.py boot/floppy_test.img /localai.bin ml/localai.bin
import sys, struct

img_path, mfs_name, src_path = sys.argv[1], sys.argv[2], sys.argv[3]
MFS_LBA, BLOCKS, INODES = 8192, 8192, 64
SB, BM, INO, DATA = MFS_LBA, MFS_LBA+1, MFS_LBA+3, MFS_LBA+11
SEC = 512

img = bytearray(open(img_path, "rb").read())

def rd(lba, n=1): 
    off = lba*SEC
    return img[off:off+n*SEC]
def wr(lba, data):
    off = lba*SEC
    img[off:off+len(data)] = data

sb = rd(SB)
magic, = struct.unpack_from("<I", sb, 0)
assert magic == 0x3153464D, f"not MFS: {magic:#x}"

bm = bytearray(rd(BM, 2))          # 1KB 位图
def balloc():
    for i in range(1, BLOCKS):
        if not (bm[i>>3] >> (i&7)) & 1:
            bm[i>>3] |= 1 << (i&7)
            return i
    raise Exception("disk full")

def inode_get(no):
    sec = rd(INO + no//8)
    p = (no % 8) * 64
    size, = struct.unpack_from("<I", sec, p)
    typ = sec[p+4]
    direct = struct.unpack_from("<11I", sec, p+8)
    ind, dind = struct.unpack_from("<II", sec, p+52)
    return size, typ, list(direct), ind, dind

def inode_put(no, size, typ, direct, ind, dind):
    sec = bytearray(rd(INO + no//8))
    p = (no % 8) * 64
    struct.pack_into("<I", sec, p, size)
    sec[p+4] = typ
    for i in range(11): struct.pack_into("<I", sec, p+8+i*4, direct[i])
    struct.pack_into("<II", sec, p+52, ind, dind)
    wr(INO + no//8, sec)

data = open(src_path, "rb").read()
nblocks = (len(data) + SEC - 1)//SEC
assert nblocks <= 11 + 128 + 128*128, "file too big"

# 分配块并写数据
direct, ind_tbl, dind_tbl = [0]*11, [], []
phys = []                            # 文件块号 -> 物理块号
ind_blk = dind_top = 0
for b in range(nblocks):
    nb = balloc()
    chunk = data[b*SEC:(b+1)*SEC]
    chunk = chunk + bytes(SEC - len(chunk))
    wr(DATA + nb, chunk)
    phys.append(nb)
    if b < 11: direct[b] = nb
    elif b - 11 < 128: ind_tbl.append(nb)
# 一级间接表落盘
if ind_tbl:
    ind_blk = balloc()
    t = bytes(struct.pack("<128I", *(ind_tbl + [0]*(128-len(ind_tbl)))))
    wr(DATA + ind_blk, t)
# 二级间接：顶层表 -> 二层表 -> 数据
dind_top = 0
if nblocks > 139:
    rest = phys[139:]                # v1.56 修复：原来错把文件块号当物理块号写进表
    groups = [rest[i:i+128] for i in range(0, len(rest), 128)]
    dind_top = balloc()
    top_entries = []
    for g in groups:
        g2 = balloc()
        wr(DATA + g2, bytes(struct.pack("<128I", *(g + [0]*(128-len(g))))))
        top_entries.append(g2)
    wr(DATA + dind_top, bytes(struct.pack("<128I", *(top_entries + [0]*(128-len(top_entries))))))

# 找空闲 inode（0 是根目录，从 1 起）
ino = None
for i in range(1, INODES):
    s, t, d, ii, dd = inode_get(i)
    if t == 0: ino = i; break
assert ino is not None, "no free inode"
inode_put(ino, len(data), 1, direct, ind_blk, dind_top)

# 根目录（inode 0）挂目录项：32B = u32 ino + 28B 名字
size, typ, droot, ir, dr = inode_get(0)
name_b = mfs_name.lstrip("/").encode()
assert len(name_b) <= 27

# 同名先删：把根目录里旧的同名 dirent 清零（旧 inode 数据留在盘上但不可达）
nblk_dir0 = (size + SEC - 1)//SEC
for b in range(nblk_dir0):
    phys = droot[b] if b < 11 else 0
    if not phys: break
    blk = bytearray(rd(DATA + phys))
    changed = False
    for off in range(0, SEC, 32):
        d = blk[off:off+32]
        if struct.unpack_from("<I", d, 0)[0] != 0 and d[4:32].rstrip(b'\x00') == name_b:
            blk[off:off+32] = bytes(32)
            changed = True
    if changed: wr(DATA + phys, blk)

entry = struct.pack("<I", ino) + name_b + bytes(28 - len(name_b))
nblk_dir = (size + SEC - 1)//SEC
placed = False
for b in range(nblk_dir):
    phys = droot[b] if b < 11 else 0
    if not phys: break
    blk = bytearray(rd(DATA + phys))
    for off in range(0, SEC, 32):
        if struct.unpack_from("<I", blk, off)[0] == 0:
            blk[off:off+32] = entry
            wr(DATA + phys, blk); placed = True; break
    if placed: break
if not placed:
    nb = balloc()
    wr(DATA + nb, entry + bytes(SEC - 32))
    if nblk_dir < 11: droot[nblk_dir] = nb
    size += 32
    inode_put(0, size, typ, droot, ir, dr)

wr(BM, bytes(bm))
open(img_path, "wb").write(img)
print(f"put {src_path} -> {mfs_name} (inode {ino}, {len(data)} bytes, {nblocks} blocks)")
