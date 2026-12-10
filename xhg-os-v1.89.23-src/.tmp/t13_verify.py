#!/usr/bin/env python3
"""独立复算 XHG OS 客户端 TLS 1.3 钥匙链与 Finished 封印，对拍 DBG 输出。"""
import hashlib, hmac, re

LOG = "/tmp/s_server4.log"

def parse_handshakes(path):
    msgs, cur = [], None
    rx = re.compile(r'(>>>|<<<) TLS [\d.]+, (?:InnerContent|Handshake|ChangeCipherSpec)'
                    r'(?: \[length (\w+)\])?(?:, (\w+))?')
    rh = re.compile(r'(>>>|<<<) TLS [\d.]+, RecordHeader')
    hexline = re.compile(r'^\s+((?:[0-9a-f]{2} )+[0-9a-f]{2})\s*$')
    for line in open(path):
        m = rx.search(line)
        if m:
            cur = [m.group(1), m.group(3) or "Inner",
                   int(m.group(2), 16) if m.group(2) else 1, bytearray()]
            msgs.append(cur)
            continue
        if rh.search(line):
            cur = None
            continue
        m = hexline.match(line)
        if m and cur is not None:
            cur[3].extend(bytes.fromhex(m.group(1).replace(" ", "")))
    return msgs

msgs = parse_handshakes(LOG)
print("parsed:", [(m[0], m[1], len(m[3])) for m in msgs][:12])

def grab(direction, name, length):
    for m in msgs:
        if m[0] == direction and m[1] == name and len(m[3]) == length:
            return bytes(m[3])
    raise SystemExit(f"missing {direction} {name} len={length}")

CH  = grab("<<<", "ClientHello", 0xa8)
SH  = grab(">>>", "ServerHello", 0x7a)
EE  = grab(">>>", "EncryptedExtensions", 6)
CRT = grab(">>>", "Certificate", 0x31a)
CV  = grab(">>>", "CertificateVerify", 0x108)
SF  = grab(">>>", "Finished", 0x24)
print(f"CH={len(CH)} SH={len(SH)} EE={len(EE)} CRT={len(CRT)} CV={len(CV)} SF={len(SF)}")

def sha256(b): return hashlib.sha256(b).digest()
def hkdf_extract(salt, ikm): return hmac.new(salt, ikm, hashlib.sha256).digest()
def hkdf_expand(prk, info, L):
    out, t, i = b"", b"", 1
    while len(out) < L:
        t = hmac.new(prk, t + info + bytes([i]), hashlib.sha256).digest()
        out += t; i += 1
    return out[:L]
def expand_label(sec, label, ctx, L):
    label = b"tls13 " + label
    info = L.to_bytes(2, 'big') + bytes([len(label)]) + label + bytes([len(ctx)]) + ctx
    return hkdf_expand(sec, info, L)
def derive_secret(sec, label, th): return expand_label(sec, label, th, 32)

# ---- X25519（RFC 7748 Montgomery 阶梯）----
P = 2**255 - 19
def x25519(k, u):
    k = bytearray(k); k[0] &= 248; k[31] &= 127; k[31] |= 64
    kk = int.from_bytes(k, 'little')
    x1 = int.from_bytes(u, 'little') % P
    x2, z2, x3, z3, swap = 1, 0, x1, 1, 0
    for t in range(254, -1, -1):
        kt = (kk >> t) & 1
        swap ^= kt
        if swap: x2, x3 = x3, x2; z2, z3 = z3, z2
        swap = kt
        A  = (x2 + z2) % P; AA = A * A % P
        B  = (x2 - z2) % P; BB = B * B % P
        E  = (AA - BB) % P
        C  = (x3 + z3) % P; D  = (x3 - z3) % P
        DA = D * A % P;     CB = C * B % P
        x3 = pow((DA + CB) % P, 2, P)
        z3 = x1 * pow((DA - CB) % P, 2, P) % P
        x2 = AA * BB % P
        z2 = E * (AA + 121665 * E) % P
    if swap: x2, x3 = x3, x2; z2, z3 = z3, z2
    return (x2 * pow(z2, P - 2, P) % P).to_bytes(32, 'little')

# ---- ChaCha20 / Poly1305（RFC 8439）----
def rot(x, n): return ((x << n) | (x >> (32 - n))) & 0xffffffff
def qr(s, a, b, c, d):
    s[a] = (s[a] + s[b]) & 0xffffffff; s[d] = rot(s[d] ^ s[a], 16)
    s[c] = (s[c] + s[d]) & 0xffffffff; s[b] = rot(s[b] ^ s[c], 12)
    s[a] = (s[a] + s[b]) & 0xffffffff; s[d] = rot(s[d] ^ s[a], 8)
    s[c] = (s[c] + s[d]) & 0xffffffff; s[b] = rot(s[b] ^ s[c], 7)
def chacha_block(key, nonce, counter):
    st = [0x61707865, 0x3320646e, 0x79622d32, 0x6b206574]
    st += [int.from_bytes(key[i*4:i*4+4], 'little') for i in range(8)]
    st += [counter] + [int.from_bytes(nonce[i*4:i*4+4], 'little') for i in range(4)]
    w = st[:]
    for _ in range(10):
        qr(w, 0, 4, 8, 12); qr(w, 1, 5, 9, 13); qr(w, 2, 6, 10, 14); qr(w, 3, 7, 11, 15)
        qr(w, 0, 5, 10, 15); qr(w, 1, 6, 11, 12); qr(w, 2, 7, 8, 13); qr(w, 3, 4, 9, 14)
    return b"".join(((w[i] + st[i]) & 0xffffffff).to_bytes(4, 'little') for i in range(16))
def chacha20(key, nonce, counter, data):
    out = bytearray()
    for i in range(0, len(data), 64):
        blk = chacha_block(key, nonce, counter + i // 64)
        out.extend(x ^ b for x, b in zip(data[i:i+64], blk))
    return bytes(out)
def poly1305(key, msg):
    r = bytearray(key[:16])
    r[3] &= 15; r[7] &= 15; r[11] &= 15; r[15] &= 15
    r[4] &= 252; r[8] &= 252; r[12] &= 252
    r = int.from_bytes(r, 'little'); s = int.from_bytes(key[16:32], 'little')
    p = (1 << 130) - 5; acc = 0
    for i in range(0, len(msg), 16):
        acc = ((acc + int.from_bytes(msg[i:i+16] + b'\x01', 'little')) * r) % p
    return ((acc + s) & ((1 << 128) - 1)).to_bytes(16, 'little')
def aead_enc(key, nonce, aad, plain):
    pk = chacha_block(key, nonce, 0)[:32]
    ct = chacha20(key, nonce, 1, plain)
    m = aad + b"\x00" * ((-len(aad)) % 16) + ct + b"\x00" * ((-len(ct)) % 16)
    m += len(aad).to_bytes(8, 'little') + len(ct).to_bytes(8, 'little')
    return ct + poly1305(pk, m)

# ---- 钥匙链复算 ----
eph_priv = bytes((i * 7 + 1) & 0xff for i in range(32))
b = SH[4:]
o = 2 + 32
sidlen = b[o]; o += 1 + sidlen
o += 2 + 1
exts_len = int.from_bytes(b[o:o+2], 'big'); o += 2
srv_pub = None
e = o
while e + 4 <= o + exts_len:
    et = int.from_bytes(b[e:e+2], 'big'); el = int.from_bytes(b[e+2:e+4], 'big')
    if et == 0x0033:
        kl = int.from_bytes(b[e+6:e+8], 'big')
        srv_pub = b[e+8:e+8+kl]
    e += 4 + el
assert srv_pub and len(srv_pub) == 32, srv_pub

shared = x25519(eph_priv, srv_pub)
zeros = b"\x00" * 32
early = hkdf_extract(zeros, zeros)
derived0 = derive_secret(early, b"derived", sha256(b""))
hs_sec = hkdf_extract(derived0, shared)
th_chsh = sha256(CH + SH)
c_hs_sec = derive_secret(hs_sec, b"c hs traffic", th_chsh)
c_hs_key = expand_label(c_hs_sec, b"key", b"", 32)
c_hs_iv  = expand_label(c_hs_sec, b"iv", b"", 12)

DBG = {
    "c_hs_sec": "74 eb 6f 7b f6 28 68 93 b3 32 0b e4 04 76 20 97 30 cf 78 92 95 36 26 9f 58 d2 a8 f8 b9 d5 ef 68",
    "client_hs_key": "8c 9c db f0 4c 36 a2 e2 10 a4 c7 93 35 6d 4d 05 e1 e3 7e f8 0a cf b4 33 9f 45 39 3e d5 28 a1 4a",
    "client_hs_iv": "fa 22 1c ee 31 05 43 78 f8 9d 75 9c",
}
def cmp(name, val, dbg_hex):
    want = bytes.fromhex(dbg_hex)
    ok = val == want
    print(f"{name}: {'MATCH' if ok else 'DIFF'}")
    if not ok:
        print("  py :", val.hex(' '))
        print("  dbg:", dbg_hex)
    return ok

cmp("c_hs_sec", c_hs_sec, DBG["c_hs_sec"])
cmp("client_hs_key", c_hs_key, DBG["client_hs_key"])
cmp("client_hs_iv", c_hs_iv, DBG["client_hs_iv"])

# ---- Finished 封印复算 ----
th_all = sha256(CH + SH + EE + CRT + CV + SF)
cfin_key = expand_label(c_hs_sec, b"finished", b"", 32)
vf = hmac.new(cfin_key, th_all, hashlib.sha256).digest()
cf = bytes([20, 0, 0, 32]) + vf
inner = cf + b"\x16"
aad = bytes([0x17, 3, 3]) + (len(inner) + 16).to_bytes(2, 'big')
record = aad + aead_enc(c_hs_key, c_hs_iv, aad, inner)
dbg_sealed = ("17 03 03 00 35 32 b0 d3 75 07 04 ba 47 3e d2 1a 66 42 8d c6 7a e3 31 9a 63 06 "
              "0c 0c 38 a5 32 04 1a 7e f7 3d ae e2 62 a3 32 16 80 0a 0d bc 1b 7e c3 d1 40 d0 "
              "4d f4 c7 30 2a 9f")
cmp("sealed_finished_record", record, dbg_sealed)
print("\nverify_data =", vf.hex(' '))
