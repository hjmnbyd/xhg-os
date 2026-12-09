#!/usr/bin/env python3
"""程序化解析 s_client -msg 日志里的 CH，对拍 binder 公式。"""
import hmac, hashlib, struct, re, sys

log = open('/tmp/cli_msg.log').read()
m = re.search(r'ClientHello\n(.*?)<<<', log, re.S)
lines = []
for ln in m.group(1).splitlines():
    mm = re.match(r'^\s{4}((?:[0-9a-f]{2} )*[0-9a-f]{2})\s*$', ln)
    if mm:
        lines.append(mm.group(1).replace(' ', ''))
hs = bytes.fromhex(''.join(lines))
print('hs_len =', len(hs), 'declared =', int.from_bytes(hs[1:4], 'big') + 4)
PSK = bytes.fromhex('ab' * 32)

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
    return hmac.new(fk, hashlib.sha256(truncated).digest(), hashlib.sha256).digest()

pos = hs.rindex(b'\x00\x21\x20')
bstart = pos + 3
real = hs[bstart:bstart + 32]
print('binder_off =', bstart)
for label in (b'ext binder', b'res binder'):
    for name, trunc in [
        ('A hs[:b-3]', hs[:bstart - 3]), ('B hs[:b]', hs[:bstart]),
        ('C hs[5:b-3]', hs[5:bstart - 3]), ('D hs[5:b]', hs[5:bstart]),
        ('E hs[:b-2]', hs[:bstart - 2]), ('F hs[:b-1]', hs[:bstart - 1]),
    ]:
        got = binder_for(trunc, label)
        mark = '  <<< 匹配!' if got == real else ''
        print(f'{label.decode():10s} {name:12s} {got.hex()[:16]}{mark}')
print('真实 binder:', real.hex())
