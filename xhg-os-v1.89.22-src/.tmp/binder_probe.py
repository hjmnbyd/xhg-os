#!/usr/bin/env python3
"""决定性实验：外部 PSK 模式下，枚举 binder 截断边界，看 openssl s_server 认哪个。"""
import socket, hmac, hashlib, os, struct, subprocess, time, sys

PSK = bytes.fromhex('ab' * 32)
ID = b'testid'
PORT = 4431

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

def binder_for(truncated, label=b'ext binder'):
    zeros = b'\x00' * 32
    early = hmac.new(zeros, PSK, hashlib.sha256).digest()
    bk = expand_label(early, label, b'', 32)
    fk = expand_label(bk, b'finished', b'', 32)
    th = hashlib.sha256(truncated).digest()
    return hmac.new(fk, th, hashlib.sha256).digest()

def build_ch(mode):
    e = b''
    e += bytes([0, 0x2b, 0, 3]) + b'\x02\x03\x04'                       # supported_versions
    e += bytes([0, 0x0a, 0, 4, 0, 2]) + b'\x00\x1d'                     # supported_groups
    ks = bytes([0, 0x1d, 0, 0x20]) + os.urandom(32)                     # key_share x25519
    e += bytes([0, 0x33]) + struct.pack('>H', len(ks) + 2) + struct.pack('>H', len(ks)) + ks
    e += bytes([0, 0x2d, 0, 2, 1, 1])                                   # psk_dhe_ke
    ident = struct.pack('>H', len(ID)) + ID + struct.pack('>I', 0)
    ident_list = struct.pack('>H', len(ident)) + ident
    binders = bytes([0, 0x21, 0x20]) + b'\x00' * 32
    psk_body = ident_list + binders
    e += bytes([0, 0x29]) + struct.pack('>H', len(psk_body)) + psk_body
    body = (b'\x03\x03' + os.urandom(32) + b'\x00'
            + struct.pack('>H', 2) + b'\x13\x01' + b'\x01\x00'
            + struct.pack('>H', len(e)) + e)
    hs = b'\x01' + len(body).to_bytes(3, 'big') + body
    pos = hs.rindex(b'\x00\x21\x20' + b'\x00' * 32)
    bstart = pos + 3                                    # 第一个 binder 字节
    if mode == 'A':  trunc = hs[:bstart - 3]            # 含头，剔 00 21 20
    elif mode == 'B': trunc = hs[:bstart]               # 含头，含 00 21 20
    elif mode == 'C': trunc = hs[5:bstart - 3]          # 不含头，剔 00 21 20
    elif mode == 'D': trunc = hs[5:bstart]              # 不含头，含 00 21 20
    else: raise SystemExit('bad mode')
    b = binder_for(trunc)
    hs = hs[:bstart] + b + hs[bstart + 32:]
    # 回填长度（扩展块长、握手长不变——占位即真实长度）
    return hs

def probe(mode):
    hs = build_ch(mode)
    rec = b'\x16\x03\x01' + struct.pack('>H', len(hs)) + hs
    s = socket.create_connection(('127.0.0.1', PORT), timeout=5)
    s.sendall(rec)
    try:
        data = s.recv(8192)
    except socket.timeout:
        data = b''
    s.close()
    return data

def main():
    log = open('/tmp/psk_srv.log', 'wb')
    srv = subprocess.Popen(
        ['openssl', 's_server', '-accept', str(PORT), '-tls1_3',
         '-psk', PSK.hex(), '-psk_identity', 'testid', '-nocert', '-www', '-msg', '-state'],
        stdout=log, stderr=log)
    time.sleep(1)
    for mode in ['A', 'B', 'C', 'D']:
        try:
            data = probe(mode)
        except Exception as ex:
            print(mode, 'EXC', ex); continue
        if not data:
            print(mode, 'no reply')
        elif data[0] == 0x15:
            print(mode, 'ALERT', data[5] if len(data) > 5 else '?', '(描述字节)',
                  'fatal' if data[0] == 0x15 else '')
        elif data[0] == 0x16:
            # ServerHello：找 0x0029（接受 PSK/恢复）或 Certificate（全量）
            if b'\x00\x29' in data[:200] and b'\x0b\x00' not in data[:400]:
                print(mode, '>>> PSK 被接受（SH 含 0x0029）')
            elif b'\x00\x29' in data[:200]:
                print(mode, 'SH 含 0x0029 但需复核')
            else:
                print(mode, '全量握手（无 0x0029）')
        print(mode, '首字节:', data[:6].hex())
    time.sleep(0.5)
    srv.terminate()

main()
