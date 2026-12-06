#!/usr/bin/env python3
"""第9轮：以 DBG 值为锚验证 transcript 与钥匙链，再对收到的 app 记录逐候选试解。"""
import hashlib, hmac, re

LOG = "/tmp/s_server9.log"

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
            msgs.append(cur); continue
        if rh.search(line):
            cur = None; continue
        m = hexline.match(line)
        if m and cur is not None:
            cur[3].extend(bytes.fromhex(m.group(1).replace(" ", "")))
    return msgs

msgs = parse_handshakes(LOG)
print("parsed:", [(m[0], m[1], len(m[3])) for m in msgs][:14])

def grab(direction, name, length=None):
    for m in msgs:
        if m[0] == direction and m[1] == name and (length is None or len(m[3]) == length):
            return bytes(m[3])
    raise SystemExit(f"missing {direction} {name}")

CH  = grab("<<<", "ClientHello")
SH  = grab(">>>", "ServerHello")
EE  = grab(">>>", "EncryptedExtensions")
CRT = grab(">>>", "Certificate")
CV  = grab(">>>", "CertificateVerify")
SF  = grab(">>>", "Finished")
CF  = grab("<<<", "Finished")
print(f"CH={len(CH)} SH={len(SH)} EE={len(EE)} CRT={len(CRT)} CV={len(CV)} SF={len(SF)} CF={len(CF)}")

def sha256(b): return hashlib.sha256(b).digest()
def hkdf_extract(salt, ikm): return hmac.new(salt, ikm, hashlib.sha256).digest()
def hkdf_expand(prk, info, L):
    out, t, i = b"", b"", 1
    while len(out) < L:
        t = hmac.new(prk, t + info + bytes([i]), hashlib.sha256).digest()
        out += t; i += 1
    return out[:L]
def expand_label(secret, label, ctx, L):
    full = b"tls13 " + label
    if isinstance(ctx, int): ctx = b""
    info = L.to_bytes(2,'big') + bytes([len(full)]) + full + bytes([len(ctx)]) + ctx
    return hkdf_expand(secret, info, L)

DBG_TH_ALL = bytes.fromhex("13af23cbf2565cd147c22b7031aeb5d8835d9e3727763a278e87f95c066058f1")
DBG_MASTER = bytes.fromhex("26c0d2795069" "61614a51b80cb698477c" "6fc46826b1fae715" "09557712353664ce")
DBG_SAPK = bytes.fromhex("732b2c96cfd625b83b5dcae28a467344e353e642e9386b4beff21a3bffc0cae1")
DBG_SAPIV = bytes.fromhex("2614bbf43ecae058bd16c9e6")

th_chsh = sha256(CH + SH)
th_sf   = sha256(CH + SH + EE + CRT + CV + SF)
print(f"\nth(CH..SH)  = {th_chsh.hex()}")
print(f"th(CH..SF)  = {th_sf.hex()}")
print(f"DBG th_all  = {DBG_TH_ALL.hex()}")
print("th(CH..SF) 与 DBG th_all 一致!" if th_sf == DBG_TH_ALL else
      f"不一致! th(CH..SF)==DBG: {th_sf==DBG_TH_ALL}, th(CH..SH)==DBG: {th_chsh==DBG_TH_ALL}")

# 用 DBG master 推 ap 钥匙（标准：expand_label(master, "s ap traffic", th(CH..SF))）
c_ap_key = expand_label(DBG_MASTER, b"c ap traffic", th_sf, 32)
s_ap_key = expand_label(DBG_MASTER, b"s ap traffic", th_sf, 32)
s_ap_iv  = expand_label(DBG_MASTER, b"s ap traffic", th_sf, 12)[:12]
c_ap_iv  = expand_label(DBG_MASTER, b"c ap traffic", th_sf, 12)[:12]
print(f"\nPy s_ap_key = {s_ap_key.hex(' ')}")
print(f"DBG s_ap_key= {DBG_SAPK.hex(' ')}  match={s_ap_key==DBG_SAPK}")
print(f"Py s_ap_iv  = {s_ap_iv.hex(' ')}  DBG={DBG_SAPIV.hex(' ')} match={s_ap_iv==DBG_SAPIV}")

# ChaCha20-Poly1305 (RFC 8439)
def rotl(x, n): return ((x << n) & 0xffffffff) | (x >> n)
def qr(s, a,b,c,d):
    s[a]=(s[a]+s[b])&0xffffffff; s[d]=rotl(s[d]^s[a],16)
    s[c]=(s[c]+s[d])&0xffffffff; s[b]=rotl(s[b]^s[c],12)
    s[a]=(s[a]+s[b])&0xffffffff; s[d]=rotl(s[d]^s[a],8)
    s[c]=(s[c]+s[d])&0xffffffff; s[b]=rotl(s[b]^s[c],7)
def chacha_block(key, counter, nonce):
    st = [0x61707865,0x3320646e,0x79622d32,0x6b206574] + [int.from_bytes(key[i*4:i*4+4],'little') for i in range(8)] + [counter] + [int.from_bytes(nonce[i*4:i*4+4],'little') for i in range(4)]
    w = st[:]
    for _ in range(10):
        qr(w,0,4,8,12); qr(w,1,5,9,13); qr(w,2,6,10,14); qr(w,3,7,11,15)
        qr(w,0,5,10,15); qr(w,1,6,11,12); qr(w,2,7,8,13); qr(w,3,4,9,14)
    return b"".join(((w[i]+st[i])&0xffffffff).to_bytes(4,'little') for i in range(16))
def chacha20(key, counter, nonce, data):
    out = bytearray()
    for i in range(0, len(data), 64):
        blk = chacha_block(key, counter + i//64, nonce)
        out.extend(x ^ b for x, b in zip(data[i:i+64], blk))
    return bytes(out)
def poly1305(key, msg):
    r = bytearray(key[:16]); r[3]&=15; r[7]&=15; r[11]&=15; r[15]&=15
    r[4]&=252; r[8]&=252; r[12]&=252
    r = int.from_bytes(r,'little'); s = int.from_bytes(key[16:],'little'); p = (1<<130)-5
    acc = 0
    for i in range(0, len(msg), 16):
        n = int.from_bytes(msg[i:i+16] + b'\x01', 'little')
        acc = ((acc + n) * r) % p
    return ((acc + s) % (1<<128)).to_bytes(16,'little')
def aead_open(key, iv12, ct, aad):
    pkey = chacha_block(key, 0, iv12)[:32]
    mac = ct[-16:]; body = ct[:-16]
    pad = (16 - len(aad)%16)%16; pad2 = (16 - len(body)%16)%16
    macdata = aad + b'\x00'*pad + body + b'\x00'*pad2 + len(aad).to_bytes(8,'little') + len(body).to_bytes(8,'little')
    if poly1305(pkey, macdata) != mac: return None
    return chacha20(key, 1, iv12, body)

REC = bytes.fromhex(
 "17 03 03 00 ea a1 91 7b 2f 9c 01 f1 c3 2d 74 47 b8 2f 2f 26 83 5c 63 73 b5 24 8f 79 1c b2 e2 b3 25 2a 36 3c d5 4e 9b 02 82 e6 ee a9 90 63 6d 64 b4 a3 4f 38 8d b5 03 cd be d5 79 2f 29 2f 54 8f 0b 38 da 0e 6d 8a a3 65 29 b4 d4 aa dc 18 a2 eb 4b 21 1e 49 c1 06 35 b8 cd 96 49 2e 38 00 fb aa 0b 22 08 0f 60 f0 75 6c 32 fb 4d bb 8f d5 9b 30 09 36 c3 65 c7 9a 06 d9 8f cc 15 e5 74 2e fc b0 21 0d 4b 8d 2f 94 03 d5 9d e5 f7 20 a8 a4 ae 5c 8c 09 06 3d 84 fe 66 66 e0 52 2f 20 22 b6 63 af c3 22 a8 29 56 af be 21 45 62 41 40 06 98 94 2a 9c 1b 4b 40 85 55 8a ef b6 0d ae 51 12 5f 36 cb 0c 92 05 b4 6a 96 2e 22 7b f3 cc e8 83 1d 6c a8 b3 9e b9 97 b9 e0 4c 49 50 0b 0a ca 1e 78 c9 b3 b2 f6 8f 86 2c 2b b6 85 0b b8 54 e8 ea 84 06".replace(" ",""))
hdr, body = REC[:5], REC[5:]
print(f"\n记录: type={hdr[0]:02x} len={int.from_bytes(hdr[3:5],'big')} body={len(body)}")

cands = [("s_ap(Py标准)", s_ap_key, s_ap_iv), ("s_ap(DBG)", DBG_SAPK, DBG_SAPIV),
         ("c_ap(Py)", c_ap_key, c_ap_iv)]
for name, k, iv in cands:
    for seq in range(4):
        n = iv[:4] + bytes(a ^ b for a, b in zip(iv[4:], seq.to_bytes(12,'little')[8:]))
        pt = aead_open(k, n, body, hdr)
        tag = "OK " if pt else "FAIL"
        info = f" pt[0]={pt[0]:02x} pt[-1]={pt[-1]:02x}" if pt else ""
        print(f"  {name} seq={seq}: tag {tag}{info}")
        if pt and pt[0] == 0x04:
            print("   明文前32:", pt[:32].hex(' '))
