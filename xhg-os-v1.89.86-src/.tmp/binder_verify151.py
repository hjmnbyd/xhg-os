#!/usr/bin/env python3
"""Extract ClientHello(s) from /tmp/net.pcap, recompute binder with known PSK, compare."""
import struct, hmac, hashlib, sys

PCSK = bytes.fromhex("29fdaf9234211568669219b996d8bac3d281d8a79e6478eabbd397cc88629454")

def read_pcap(path):
    data = open(path, "rb").read()
    gh = data[:24]
    magic = data[:4]
    if magic == b"\xd4\xc3\xb2\xa1":
        endian = "<"
    elif magic == b"\xa1\xb2\xc3\xd4":
        endian = ">"
    else:
        raise SystemExit("not pcap")
    off = 24
    pkts = []
    while off + 16 <= len(data):
        ts, tus, caplen, origlen = struct.unpack(endian + "IIII", data[off:off+16])
        off += 16
        pkts.append(data[off:off+caplen])
        off += caplen
    return pkts

def tcp_payloads(pkts, dport=443):
    out = []
    for p in pkts:
        if len(p) < 34: continue
        if p[12:14] != b"\x08\x00": continue  # IPv4
        ihl = (p[14] & 0x0F) * 4
        proto = p[14+9]
        if proto != 6: continue
        ip_start = 14
        tcp_start = ip_start + ihl
        sport, dport_ = struct.unpack(">HH", p[tcp_start:tcp_start+4])
        doff = (p[tcp_start+12] >> 4) * 4
        payload = p[tcp_start+doff:]
        if dport_ == dport and payload:
            out.append((sport, payload))
    return out

def parse_client_hello(payload):
    """payload = TLS record(s). Find handshake type 1 (ClientHello). Return (ch_full_msg incl 4-byte header, psk_ext_bytes, identities_bytes, binder_blob)"""
    # concatenate handshake messages across records crudely
    hs = b""
    off = 0
    while off + 5 <= len(payload):
        ctype = payload[off]
        ln = struct.unpack(">H", payload[off+3:off+5])[0]
        rec = payload[off+5:off+5+ln]
        if ctype == 22:
            hs += rec
        off += 5 + ln
    # parse handshake messages
    hoff = 0
    while hoff + 4 <= len(hs):
        mtype = hs[hoff]
        mlen = int.from_bytes(hs[hoff+1:hoff+4], "big")
        msg = hs[hoff+4:hoff+4+mlen]
        if mtype == 1:
            return hs[hoff:hoff+4+mlen]
        hoff += 4 + mlen
    return None

def parse_psk_ext(ch_msg):
    # ch_msg includes 4-byte handshake header
    body = ch_msg[4:]
    o = 2 + 32
    o += 1 + int.from_bytes(body[o:o+1], "big")  # session id
    o += 2 + int.from_bytes(body[o:o+2], "big")  # cipher suites
    o += 1 + int.from_bytes(body[o:o+1], "big")  # compression
    ext_len = int.from_bytes(body[o:o+2], "big")
    o += 2
    end = o + ext_len
    res = None
    while o + 4 <= end:
        etype, elen = struct.unpack(">HH", body[o:o+4])
        edata = body[o+4:o+4+elen]
        if etype == 0x0029:
            res = edata
        o += 4 + elen
    return res

def binder_truncate_variantA(ch_msg):
    """Truncate to end of identities field (inclusive); binders list incl its 3-byte length removed."""
    psk = parse_psk_ext(ch_msg)
    if psk is None:
        return None, None
    # psk: identity_list_len(2) [identity_len(2) identity ...] binders_len(1) [binder_len(1) binder ...]
    ilen = struct.unpack(">H", psk[0:2])[0]
    id_end = 2 + ilen
    identities = psk[2:2+ilen]
    binders = psk[id_end:]
    blen = struct.unpack(">H", binders[0:2])[0]  # binders<32..2^16-1>: 2-byte length
    blist = binders[2:2+blen]
    # binder(s): first binder
    b1len = blist[0]
    b1 = blist[1:1+b1len]
    # truncated message: remove binders section (2 + blen bytes) from end
    trunc = ch_msg[:len(ch_msg) - (2 + blen)]
    return trunc, b1

def hkdf_expand_label(secret, label, context, length):
    full_label = b"tls13 " + label
    info = struct.pack(">H", length) + bytes([len(full_label)]) + full_label + bytes([len(context)]) + context
    out = b""
    prev = b""
    i = 1
    while len(out) < length:
        prev = hmac.new(secret, prev + info + bytes([i]), hashlib.sha256).digest()
        out += prev
        i += 1
    return out[:length]

def res_binder(psk_bytes, trunc_msg):
    h = hashlib.sha256
    zeros = b"\x00" * 32
    early = hkdf_expand_label(hkdf_expand_label(psk_bytes, b"early secret", b"", 32), b"derived", h(b"").digest(), 32)
    empty_hash = h(b"").digest()
    bk = hkdf_expand_label(early, b"res binder", empty_hash, 32)
    fk = hkdf_expand_label(bk, b"finished", b"", 32)
    th = h(trunc_msg).digest()
    return hmac.new(fk, th, h).digest()

pkts = read_pcap("/tmp/net.pcap")
flows = {}
for sport, payload in tcp_payloads(pkts):
    flows.setdefault(sport, b"")
    flows[sport] += payload

for sport, data in sorted(flows.items()):
    ch = parse_client_hello(data)
    if ch is None: continue
    trunc, b1 = binder_truncate_variantA(ch)
    if trunc is None:
        print(f"port {sport}: CH without PSK ext (len {len(ch)})")
        continue
    calc = res_binder(PCSK, trunc)
    print(f"port {sport}: CH len {len(ch)}, identities {len(trunc and '')}, binder in CH = {b1.hex()}")
    print(f"  recomputed (PSK 29fdaf..) = {calc.hex()}")
    print(f"  MATCH" if calc == b1 else "  MISMATCH")
