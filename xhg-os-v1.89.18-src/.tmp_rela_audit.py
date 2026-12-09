#!/usr/bin/env python3
"""宿主侧 DT_RELA 审计（12-09 13:33 大肥鱼自主唤醒班）。
背景：v1.89.14 压测 pf 签名跨批逐位复现（rip=ld.so+0x20497，cr2=0xbb89eb79e7eed236，
确定性）⇒ 主嫌=装载器把重定位表装歪/读到未初始化区。本脚本在宿主侧：
  1) 解析 disk3 XHGFFS3 清单，提取全部 ELF；
  2) 逐个解析 PT_DYNAMIC 的 DT_RELA/DT_RELASZ/DT_RELAENT/DT_RELACOUNT，
     核对表区间是否落在某 PT_LOAD 的文件数据内、vaddr 是否等于文件偏移；
  3) 全仓搜 cr2 字节序列（LE: 36 d2 ee e7 79 eb 89 bb），定位垃圾来源。
"""
import struct, sys, os

DISK = '/root/workspace/projects/2977790/os/boot/disk3.img'
CR2 = bytes.fromhex('36d2eee779eb89bb')  # 0xbb89eb79e7eed236 小端
OUT = '/tmp/rela_audit'
os.makedirs(OUT, exist_ok=True)

img = open(DISK, 'rb').read()
assert img[:7] == b'XHGFFS3', img[:8]
count = struct.unpack_from('<I', img, 7)[0]
print(f'条目数 {count}')
files = []
for i in range(count):
    off = 512 + i * 72
    name = img[off:off + 56].split(b'\0')[0].decode()
    lba, nsec, size, _ = struct.unpack_from('<IIII', img, off + 56)
    files.append((name, lba * 512, size))

def dyn_tags(data):
    """返回 PT_DYNAMIC 内容里的 tag->val 字典与 PT_LOAD 列表。"""
    assert data[:4] == b'\x7fELF'
    is64 = data[4] == 2
    assert is64
    e_phoff = struct.unpack_from('<Q', data, 0x20)[0]
    e_phentsize, e_phnum = struct.unpack_from('<HH', data, 0x36)
    loads, dyn = [], None
    for i in range(e_phnum):
        p = e_phoff + i * e_phentsize
        p_type = struct.unpack_from('<I', data, p)[0]
        p_offset, p_vaddr = struct.unpack_from('<QQ', data, p + 8)
        p_filesz = struct.unpack_from('<Q', data, p + 32)[0]
        if p_type == 1:
            loads.append((p_offset, p_vaddr, p_filesz))
        elif p_type == 2:
            dyn = data[p_offset:p_offset + p_filesz]
    tags = {}
    if dyn:
        for j in range(0, len(dyn) - 15, 16):
            tag, val = struct.unpack_from('<qQ', dyn, j)
            if tag == 0:
                break
            tags.setdefault(tag, val)
    return loads, tags

DT = {'DT_RELA': 7, 'DT_RELASZ': 8, 'DT_RELAENT': 9, 'DT_RELACOUNT': 23,
      'DT_JMPREL': 23 + 10, 'DT_PLTRELSZ': 2, 'DT_SYMTAB': 6, 'DT_STRTAB': 5}
DT_JMPREL, DT_PLTRELSZ = 23, 2

hits_cr2 = []
print(f'{"name":44s} {"RELA vaddr":>12s} {"sz":>8s} {"ent":>4s} {"cnt":>6s}  in_load vaddr==off')
for name, foff, size in files:
    data = img[foff:foff + size]
    # 3) 全仓搜 cr2 字节
    pos = data.find(CR2)
    while pos != -1:
        hits_cr2.append((name, pos))
        pos = data.find(CR2, pos + 1)
    if data[:4] != b'\x7fELF':
        continue
    try:
        loads, tags = dyn_tags(data)
    except Exception as e:
        print(f'{name:44s} 解析失败: {e}')
        continue
    rela = tags.get(7)
    if rela is None:
        print(f'{name:44s} （无 DT_RELA）')
        continue
    rsz = tags.get(8, 0)
    rent = tags.get(9, 24)
    rcnt = tags.get(23, 0)
    jmprel = tags.get(DT_JMPREL)
    # RELA 表是否落在某 PT_LOAD 文件数据内
    in_load = any(lo <= rela and rela + rsz <= lo + fsz for lo, va, fsz in loads)
    # vaddr==文件偏移 假设核对：RELA 所在 LOAD 的 vaddr 与 offset 是否相等
    veq = None
    for lo, va, fsz in loads:
        if lo <= rela < lo + fsz:
            veq = (va == lo)
            break
    print(f'{name:44s} {rela:#12x} {rsz:8d} {rent:4d} {rcnt:6d}  {str(in_load):7s} {veq}')

print('\n=== cr2 字节序列命中 ===')
for name, pos in hits_cr2:
    print(f'  {name}  文件偏移 {pos:#x}')
if not hits_cr2:
    print('  （全仓无命中——垃圾不来自文件原文，指向装裁后内存被写坏或读到映射洞）')
