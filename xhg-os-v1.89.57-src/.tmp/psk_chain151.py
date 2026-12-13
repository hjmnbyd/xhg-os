#!/usr/bin/env python3
"""从 keylog + pcap 转录重建服务端派生链，逐级对比内核探针读数。"""
import struct, hmac, hashlib

DBGHS  = bytes.fromhex("94356b980e310ab3c261d0feccc0b3e161fa8af1f8baa4ad0be2069e98cd3525")
DBGRMS = bytes.fromhex("c805667e7c250cce4c61a552db13159ff960182e62af3646ee796bc6bc1a3a")
DBGPSK2= None  # 屏幕读数短1字符，暂不参与比对
h = hashlib.sha256

def expand(prk, info, ln):
    out, prev, i = b"", b"", 1
    while len(out) < ln:
        prev = hmac.new(prk, prev + info + bytes([i]), h).digest(); out += prev; i += 1
    return out[:ln]

def expand_label(secret, label, context, ln):
    fl = b"tls13 " + label
    info = struct.pack(">H", ln) + bytes([len(fl)]) + fl + bytes([len(context)]) + context
    return expand(secret, info, ln)

def derive_secret(secret, label, th):
    return expand_label(secret, label, th, 32)

# ---- pcap ----
def read_pcap(path):
    data = open(path, "rb").read()
    endian = "<" if data[:4] == b"\xd4\xc3\xb2\xa1" else ">"
    off, pkts = 24, []
    while off + 16 <= len(data):
        ts, tus, caplen, origlen = struct.unpack(endian + "IIII", data[off:off+16])
        off += 16
        pkts.append(data[off:off+caplen]); off += caplen
    return pkts

def tcp_payloads2(pkts):
    out = []
    for p in pkts:
        if len(p) < 34 or p[12:14] != b"\x08\x00": continue
        ihl = (p[14] & 0x0F) * 4
        if p[14+9] != 6: continue
        t = 14 + ihl
        sport, dport_ = struct.unpack(">HH", p[t:t+4])
        doff = (p[t+12] >> 4) * 4
        pl = p[t+doff:]
        if (dport_ == 443 or sport == 443) and pl and pl.strip(b"\x00"):
            out.append((sport, dport_, pl))
    return out

pkts = read_pcap("/tmp/net.pcap")
flows = {}   # (loport, hiport) -> [client_bytes, server_bytes]
for sport, dport, pl in tcp_payloads2(pkts):
    key = (min(sport, dport), max(sport, dport))
    idx = 0 if dport == 443 else 1
    flows.setdefault(key, [b"", b""])[idx] += pl

def handshake_stream(data):
    """concat record payloads of content type 22"""
    hs, off = b"", 0
    while off + 5 <= len(data):
        ct = data[off]; ln = struct.unpack(">H", data[off+3:off+5])[0]
        if ct == 22: hs += data[off+5:off+5+ln]
        off += 5 + ln
    return hs

def split_msgs(hs):
    msgs, o = [], 0
    while o + 4 <= len(hs):
        mlen = int.from_bytes(hs[o+1:o+4], "big")
        msgs.append(hs[o:o+4+mlen]); o += 4 + mlen
    return msgs

# first connection = lowest source port
sports = sorted(flows)
c1 = handshake_stream(flows[sports[0]][0] + flows[sports[0]][1])
msgs1 = split_msgs(c1)
types1 = [m[0] for m in msgs1]
print("conn1 msgs:", [hex(t) for t in types1])
# TH(CH..SH): find SH (type 2) index
sh_idx = types1.index(2)
th1 = h(b"".join(msgs1[:sh_idx+1])).digest()

keylog = {}
for line in open("/tmp/keylog"):
    parts = line.split()
    if len(parts) == 3 and not line.startswith("#"):
        keylog[parts[0]] = (bytes.fromhex(parts[1]), bytes.fromhex(parts[2]))
cl_secret = keylog["CLIENT_HANDSHAKE_TRAFFIC_SECRET"][1]
sv_secret = keylog["SERVER_HANDSHAKE_TRAFFIC_SECRET"][1]

# 验证 DBGHS：c_hs_traffic = ExpandLabel(hs_secret,"c hs traffic",TH(CH..SH))
chk_c = expand_label(DBGHS, b"c hs traffic", th1, 32)
chk_s = expand_label(DBGHS, b"s hs traffic", th1, 32)
print("DBGHS check: client", chk_c == cl_secret, "server", chk_s == sv_secret)

# master = Extract(Derive-Secret(hs,"derived",Hash("")), 0)
empty_hash = h(b"").digest()
derived1 = expand_label(DBGHS, b"derived", empty_hash, 32)
master = hmac.new(derived1, b"\x00"*32, h).digest()

# TH(CH..CF)：CF = 客户端 Finished（type 20），内核在发完后入转录
# 从 keylog 验证 cfin：vf = HMAC(ExpandLabel(cl_hs,"finished",""), TH(CH..SF))
sf_idx = max(i for i, t in enumerate(types1) if t == 20 and i < sh_idx + 10) if 20 in types1[:sh_idx+10] else None
# 找 server finished（服务器发的那条 type20，在 EE/Cert/CV 之后）
sf_i = next(i for i, t in enumerate(types1) if t == 20)
th_sf = h(b"".join(msgs1[:sf_i+1])).digest()
cfin_key = expand_label(cl_secret, b"finished", b"", 32)
vf = hmac.new(cfin_key, th_sf, h).digest()
cf_msg = bytes([20, 0, 0, 32]) + vf
th_cf = h(b"".join(msgs1[:sf_i+1]) + cf_msg).digest()

rms = derive_secret(master, b"res master", th_cf)
print("DBGRMS check:", rms == DBGRMS, rms.hex())

# PSK：两条 NST 的 nonce 分别是 8 字节 00...00 和 00...01
psk0 = expand_label(rms, b"resumption", b"\x00"*8, 32)
psk1 = expand_label(rms, b"resumption", b"\x00"*7 + b"\x01", 32)
print("PSK(nonce0):", psk0.hex())
print("PSK(nonce1):", psk1.hex())
print("DBGPSK2: skipped (reading incomplete)")

# binder 复算：第二连 CH
c2 = handshake_stream(flows[sports[1]][0])
msgs2 = split_msgs(c2)
ch2 = next(m for m in msgs2 if m[0] == 1 and b"\x00\x29" in m[-80:])
psk_ext = None
body = ch2[4:]
o = 2 + 32
o += 1 + body[o]
o += 2 + int.from_bytes(body[o:o+2], "big")
o += 1 + body[o]
extlen = int.from_bytes(body[o:o+2], "big"); o += 2
end = o + extlen
while o + 4 <= end:
    et, el = struct.unpack(">HH", body[o:o+4])
    if et == 0x0029: psk_ext = body[o+4:o+4+el]
    o += 4 + el
ilen = int.from_bytes(psk_ext[0:2], "big")
binders = psk_ext[2+ilen:]
blen = int.from_bytes(binders[0:2], "big")
b_in_ch = binders[2+1:2+1+32]
trunc = ch2[:len(ch2) - (2 + blen)]

def binder(psk):
    early = expand_label(expand_label(psk, b"early secret", b"", 32), b"derived", empty_hash, 32)
    bk = expand_label(early, b"res binder", empty_hash, 32)
    fk = expand_label(bk, b"finished", b"", 32)
    return hmac.new(fk, h(trunc).digest(), h).digest()

print("CH2 binder :", b_in_ch.hex())
print("binder(psk0):", binder(psk0).hex(), binder(psk0) == b_in_ch)
print("binder(psk1):", binder(psk1).hex(), binder(psk1) == b_in_ch)
print("binder(DBGPSK2):", binder(DBGPSK2).hex(), binder(DBGPSK2) == b_in_ch)
