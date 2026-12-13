# -*- coding: utf-8 -*-
# 把 FP32 model.bin 量化成 XHG OS 端侧 int8 模型 localai.bin
# 格式: "XAI1" + cfg[5] + exp表(1024*i16) + gelu表(2048*i16)
#       + wte_sc + wpe_sc + wte(int8) + wpe(int8)
#       + 每层: ln1g,ln1b,ln2g,ln2b(i16 Q12) + bqkv,bo,b1,b2(i32 Q12)
#              + sc_wqkv,sc_wo,sc_w1,sc_w2(i32 Q16) + wqkv,wo,w1,w2(int8)
import struct, sys, math

SRC = sys.argv[1] if len(sys.argv) > 1 else "model_small.bin"
DST = sys.argv[2] if len(sys.argv) > 2 else "localai.bin"

Q12 = 4096
EXPN, GELUN = 1024, 2048

f = open(SRC, "rb")
cfg = struct.unpack("<5i", f.read(20))
V, CTX, D, NH, NL = cfg
assert (V, CTX, D, NH, NL) == (256, 48, 64, 4, 2), f"config mismatch: {cfg}"

def r32(n): return struct.unpack(f"<{n}f", f.read(4*n))
wte = r32(V*D); wpe = r32(CTX*D); lnfg = r32(D); lnfb = r32(D)
layers = []
for l in range(NL):
    lay = {}
    lay["ln1g"] = r32(D); lay["ln1b"] = r32(D)
    lay["wqkv"] = r32(D*3*D); lay["bqkv"] = r32(3*D)
    lay["wo"] = r32(D*D); lay["bo"] = r32(D)
    lay["ln2g"] = r32(D); lay["ln2b"] = r32(D)
    lay["w1"] = r32(D*4*D); lay["b1"] = r32(4*D)
    lay["w2"] = r32(4*D*D); lay["b2"] = r32(D)
    layers.append(lay)
f.close()

def q8(vals):
    m = max(abs(v) for v in vals) or 1e-8
    scale = m / 127.0
    qs = [max(-127, min(127, round(v/scale))) for v in vals]
    sc_q16 = round(scale * 65536)
    return qs, sc_q16

def q12_16(vals):
    return [max(-32767, min(32767, round(v*Q12))) for v in vals]

def q12_32(vals):
    return [round(v*Q12) for v in vals]

out = bytearray()
out += b"XAI1"
out += struct.pack(">5i", *cfg)
# exp 表: exp(-i/64)*4096, i 是 Q12 输入 >> 6
for i in range(EXPN):
    out += struct.pack(">h", max(0, min(32767, round(math.exp(-i/64.0)*Q12))))
# gelu 表: 输入 x_q12 = -32768 + i*32 (真实 [-8, 8)), 输出 Q12
def gelu(x):
    return 0.5*x*(1+math.tanh(math.sqrt(2/math.pi)*(x+0.044715*x**3)))
for i in range(GELUN):
    x = (-32768 + i*32) / Q12
    out += struct.pack(">h", max(-32767, min(32767, round(gelu(x)*Q12))))

qs, sc = q8(wte); out += struct.pack(">i", sc); out += struct.pack(f">{len(qs)}b", *qs)
qs, sc = q8(wpe); out += struct.pack(">i", sc); out += struct.pack(f">{len(qs)}b", *qs)
for lay in layers:
    for k in ["ln1g","ln1b","ln2g","ln2b"]:
        out += struct.pack(f">{D}h", *q12_16(lay[k]))
    for k in ["bqkv","bo","b1","b2"]:
        n = len(lay[k]); out += struct.pack(f">{n}i", *q12_32(lay[k]))
    for k in ["wqkv","wo","w1","w2"]:
        qs, sc = q8(lay[k]); out += struct.pack(">i", sc); out += struct.pack(f">{len(qs)}b", *qs)
# v1.56 修复：最终 LN 的 lnfg/lnfb 此前漏写，内核端全零
out += struct.pack(f">{D}h", *q12_16(lnfg))
out += struct.pack(f">{D}h", *q12_16(lnfb))

open(DST, "wb").write(bytes(out))
print(f"quantized {SRC} -> {DST}: {len(out)} bytes")
