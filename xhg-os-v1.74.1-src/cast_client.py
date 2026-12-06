#!/usr/bin/env python3
"""投屏客机端：连 XHG OS 的 9800 端口，发 g 要帧，收 RGB 存成 PNG。
用法：python3 cast_client.py [帧数]（默认 1 帧，存 .tmp/cast_frame_N.png）"""
import socket, struct, sys, os
from PIL import Image

HOST, PORT = "127.0.0.1", 19800
TMP = "/root/workspace/29d6d5b8-831e-4168-9015-ef2991d84c44/.tmp"
os.makedirs(TMP, exist_ok=True)

n = int(sys.argv[1]) if len(sys.argv) > 1 else 1
for i in range(n):
    s = socket.create_connection((HOST, PORT), timeout=60)
    s.sendall(b"g")
    hdr = b""
    while len(hdr) < 12:
        c = s.recv(12 - len(hdr))
        if not c:
            raise SystemExit("connection closed before header")
        hdr += c
    if hdr[:8] != b"XHGCAST1":
        raise SystemExit("bad magic: %r" % hdr[:8])
    w, h = struct.unpack("<HH", hdr[8:12])
    need = w * h * 3
    data = b""
    while len(data) < need:
        c = s.recv(min(65536, need - len(data)))
        if not c:
            raise SystemExit("connection closed mid-frame (%d/%d)" % (len(data), need))
        data += c
    s.sendall(b"q")
    s.close()
    img = Image.frombytes("RGB", (w, h), data)
    img = img.resize((w * 4, h * 4), Image.NEAREST)   # 放大 4 倍看得清
    out = "%s/cast_frame_%d.png" % (TMP, i)
    img.save(out)
    print("frame %d: %dx%d -> %s" % (i, w, h, out))
