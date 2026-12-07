#!/usr/bin/env python3
"""用 s_client 真实 CH（binder 已被服务器接受）对拍 Python 公式与截断边界。"""
import hmac, hashlib, struct

hx = """
01 00 01 0d 03 03 16 c1 b4 4c 85 f8 3f 80 97 da
61 ff 76 4f 3c c6 f0 12 e6 71 41 91 fd 6f c3 5e
0f b7 3f ce b3 1f 20 24 71 e6 f3 80 98 e2 27 a3
e8 bc 9d 11 8a ee 5e 5a 26 00 f4 0c bb f1 ed e3
92 d1 05 96 7d 32 23 00 08 13 02 13 03 13 01 00
ff 01 00 00 bc 00 0b 00 04 03 00 01 02 00 0a 00
16 00 14 00 1d 00 17 00 1e 00 19 00 18 01 00 01
01 01 02 01 03 01 04 00 23 00 00 00 16 00 00 00
17 00 00 00 0d 00 1e 00 1c 04 03 05 03 06 03 08
07 08 08 08 09 08 0a 08 0b 08 04 08 05 08 06 04
01 05 01 06 01 00 2b 00 03 02 03 04 00 2d 00 02
01 01 00 33 00 26 00 24 00 1d 00 20 ea 0e ea ca
22 8e 72 5c 5e 62 6e bc 16 fa 80 da 00 ed 1b c3
94 25 e2 89 19 c9 15 19 49 cf da 0a 00 29 00 31
00 0c 00 06 74 65 73 74 69 64 00 00 00 00 00 21
20 54 61 10 af 5c 56 37 2c a4 d5 5f 79 81 3b d1
68 3c c6 36 a3 63 db 87 29 1f 7e 4c c0 3b a7 d1
0f
"""
hs = bytes.fromhex(''.join(hx.split()))
PSK = bytes.fromhex('ab' * 32)
real_binder = hs[-32:]
assert hs[0] == 0x01 and len(hs) == 0x111, (len(hs),)

def hkdf_expand(prk, info, L):
    out, t, i = b'', b'', 1
    while len(out) < L:
        t = hmac.new(prk, t + info + bytes([i]), hashlib.sha256).digest()
        out += t; i += 1
    return out[:L]

def expand_label(secret, label, ctx, L):
    hl = b'tls13 ' + label
    full = struct.pack('>H', L) + bytes([len(hl)]) + hl + bytes([len(ctx)]) + ctx
    return hkdf_expand(secret, full, L)

def binder_for(truncated, label):
    zeros = b'\x00' * 32
    early = hmac.new(zeros, PSK, hashlib.sha256).digest()
    bk = expand_label(early, label, b'', 32)
    fk = expand_label(bk, b'finished', b'', 32)
    th = hashlib.sha256(truncated).digest()
    return hmac.new(fk, th, hashlib.sha256).digest()

pos = hs.rindex(b'\x00\x21\x20')          # binders 列表长 + 条目长
bstart = pos + 3
print('binder_off =', bstart, ' hs_len =', len(hs))
for label in (b'ext binder', b'res binder'):
    for name, trunc in [
        ('A 头+剔002120  hs[:b-3]', hs[:bstart - 3]),
        ('B 头+含002120  hs[:b]  ', hs[:bstart]),
        ('C 体+剔002120  hs[5:b-3]', hs[5:bstart - 3]),
        ('D 体+含002120  hs[5:b]  ', hs[5:bstart]),
        ('E 头+剔0021    hs[:b-2]', hs[:bstart - 2]),
        ('F 头+剔20      hs[:b-1]', hs[:bstart - 1]),
    ]:
        got = binder_for(trunc, label)
        mark = '  <<< 匹配!' if got == real_binder else ''
        print(f'{label.decode():10s} {name}  {got.hex()[:16]}{mark}')
print('真实 binder:', real_binder.hex())
