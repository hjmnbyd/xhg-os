#!/usr/bin/env python3
"""修正公式后的外部 PSK 探针：binder_key 用 Hash("") 上下文，截断=A。"""
import socket, hmac, hashlib, os, struct, subprocess, time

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

def binder_for(truncated):
    zeros = b'\x00' * 32
    early = hmac.new(zeros, PSK, hashlib.sha256).digest()
    bk = expand_label(early, b'ext binder', hashlib.sha256(b'').digest(), 32)
    fk = expand_label(bk, b'finished', b'', 32)
    return hmac.new(fk, hashlib.sha256(truncated).digest(), hashlib.sha256).digest()

e = b''
e += bytes([0, 0x2b, 0, 3]) + b'\x02\x03\x04'
e += bytes([0, 0x0a, 0, 4, 0, 2]) + b'\x00\x1d'
ks = bytes([0, 0x1d, 0, 0x20]) + os.urandom(32)
e += bytes([0, 0x33]) + struct.pack('>H', len(ks) + 2) + struct.pack('>H', len(ks)) + ks
e += bytes([0, 0x2d, 0, 2, 1, 1])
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
bstart = pos + 3
b = binder_for(hs[:bstart - 3])
hs = hs[:bstart] + b + hs[bstart + 32:]

log = open('/tmp/psk_srv.log', 'wb')
srv = subprocess.Popen(['openssl', 's_server', '-accept', str(PORT), '-tls1_3',
                        '-psk', PSK.hex(), '-psk_identity', 'testid', '-nocert',
                        '-www', '-msg', '-state'], stdout=log, stderr=log)
time.sleep(1)
s = socket.create_connection(('127.0.0.1', PORT), timeout=5)
s.sendall(b'\x16\x03\x01' + struct.pack('>H', len(hs)) + hs)
try:
    data = s.recv(8192)
except socket.timeout:
    data = b''
s.close()
time.sleep(0.3)
srv.terminate()
if data and data[0] == 0x16:
    print('ServerHello 收到，SH 含 0x0029:', b'\x00\x29' in data[:200])
elif data:
    print('Alert:', data.hex())
else:
    print('无响应')
