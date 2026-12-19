/* ============================================================
 * MiniOS v1.34 — XHG Turbo X 自研哈希（XHG-Hash-256，v0.1）
 * 用户自研密码家族 XHG 的哈希分支：骨架沿用 SHA-2 结构，
 * 常数与移位量全部自选——
 *   IV = 前 8 个质数的四次方根小数部分；
 *   K  = 前 64 个质数的五次方根小数部分。
 * 已知答案（与 Python 版逐位对齐，2026-11-21）：
 *   空串        95751c9e ...
 *   "abc"       5a13e550 ...
 *   "XHG Turbo X" 9ea8aa14 ...
 * 这份头文件是唯一实现：内核（xhg.c / post.c / shell.c）和
 * 构建工具（tools/xhgseal.c）都包含它，保证两边逐位一致——
 * 开机指纹校验才不会冤枉好人。
 * ============================================================ */
#ifndef MINIOS_XHG_TX_H
#define MINIOS_XHG_TX_H

/* 沙箱内核是 freestanding（无 stdint），借 kernel.h 的类型；
   主机工具编译时在前面自己 typedef 一份 */
#ifndef _MINIOS_KERNEL_TYPES
typedef unsigned char  u8;
typedef unsigned int   u32;
typedef unsigned long  u64;
#endif

#define XHG_ROR32(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

/* 消息扩展与轮函数：自选移位量（SHA-256 用 7/18/3、17/19/10、2/13/22、6/11/25） */
#define XHG_TX_SIGMA0(x)  (XHG_ROR32(x,5)  ^ XHG_ROR32(x,15) ^ ((x) >> 4))
#define XHG_TX_SIGMA1(x)  (XHG_ROR32(x,13) ^ XHG_ROR32(x,25) ^ ((x) >> 7))
#define XHG_TX_BSIGMA0(x) (XHG_ROR32(x,4)  ^ XHG_ROR32(x,14) ^ XHG_ROR32(x,24))
#define XHG_TX_BSIGMA1(x) (XHG_ROR32(x,3)  ^ XHG_ROR32(x,15) ^ XHG_ROR32(x,21))

static const u32 XHG_TX_IV[8] = {
    0x306FE0A3u,0x50EA39FCu,0x7ECF2D7Fu,0xA0675250u,
    0xD2378F80u,0xE619A6F9u,0x07D1AD9Cu,0x1679E7CDu};

static const u32 XHG_TX_K[64] = {
    0x2611186Bu,0x3EE8390Du,0x6135F68Du,0x79CC4519u,0x9D8A7A87u,0xAB9750F4u,0xC328BCAEu,0xCD4EC427u,
    0xDF469D1Fu,0xF604B088u,0xFCC25D1Bu,0x0F15A6F7u,0x1A04960Au,0x1F2AD772u,0x28EA9EA1u,0x365D0446u,
    0x42A47E4Du,0x46836F3Eu,0x518BF751u,0x58786EF6u,0x5BD0DE21u,0x656E36ECu,0x6B853653u,0x743A9E75u,
    0x7F233469u,0x8452EB05u,0x86DB0F3Bu,0x8BCDB563u,0x8E38E0E4u,0x92F47092u,0xA287750Au,0xA6B9C057u,
    0xACD50167u,0xAED1EAB5u,0xB86DFA02u,0xBA4A0C22u,0xBFC09E03u,0xC50D0FA7u,0xC87F52FDu,0xCD8B89D1u,
    0xD27461D9u,0xD40FD701u,0xDBE43234u,0xDD6AF2D8u,0xE06ED5ACu,0xE1EC15CDu,0xEA9D53F5u,0xF2EB85E1u,
    0xF59BE8BEu,0xF6F0782Fu,0xF9928368u,0xFD746D2Au,0xFEBB4B6Fu,0x04FDD1ECu,0x08A6F81Fu,0x0C3EC688u,
    0x0FC5F1DAu,0x10EF6B6Eu,0x14616DD7u,0x16A4FAFBu,0x17C448DAu,0x1D48E93Eu,0x24C3282Fu,0x26D93D0Au};

typedef struct { u32 h[8]; u64 total; u8 buf[64]; u32 blen; } xhgtx_t;

static void xhgtx_init(xhgtx_t *c) {
    for (int i = 0; i < 8; i++) c->h[i] = XHG_TX_IV[i];
    c->total = 0; c->blen = 0;
}

static void xhgtx_compress(u32 h[8], const u8 blk[64]) {
    u32 w[64], a, b, c, d, e, f, g, hh, t1, t2;
    for (int i = 0; i < 16; i++)
        w[i] = ((u32)blk[4*i] << 24) | ((u32)blk[4*i+1] << 16) |
               ((u32)blk[4*i+2] << 8) | (u32)blk[4*i+3];
    for (int i = 16; i < 64; i++)
        w[i] = w[i-16] + XHG_TX_SIGMA0(w[i-15]) + w[i-7] + XHG_TX_SIGMA1(w[i-2]);
    a=h[0]; b=h[1]; c=h[2]; d=h[3]; e=h[4]; f=h[5]; g=h[6]; hh=h[7];
    for (int i = 0; i < 64; i++) {
        t1 = hh + XHG_TX_BSIGMA1(e) + ((e & f) ^ ((~e) & g)) + XHG_TX_K[i] + w[i];
        t2 = XHG_TX_BSIGMA0(a) + ((a & b) ^ (a & c) ^ (b & c));
        hh=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
}

static void xhgtx_update(xhgtx_t *c, const void *data, u64 len) {
    const u8 *p = (const u8 *)data;
    c->total += len;
    while (len) {
        u64 n = (u64)(64 - c->blen) < len ? (u64)(64 - c->blen) : len;
        for (u64 i = 0; i < n; i++) c->buf[c->blen + i] = p[i];
        c->blen += (u32)n; p += n; len -= n;
        if (c->blen == 64) { xhgtx_compress(c->h, c->buf); c->blen = 0; }
    }
}

static void xhgtx_final(xhgtx_t *c, u8 out[32]) {
    u64 bits = c->total * 8;
    u8 pad[72];
    u32 padlen = (c->blen < 56) ? (u32)(64 - c->blen) : (u32)(128 - c->blen);
    for (u32 i = 0; i < padlen; i++) pad[i] = 0;
    pad[0] = 0x80;
    for (int i = 0; i < 8; i++) pad[padlen - 8 + i] = (u8)(bits >> (56 - 8*i));
    xhgtx_update(c, pad, padlen);
    for (int i = 0; i < 8; i++) {
        out[4*i]   = (u8)(c->h[i] >> 24);
        out[4*i+1] = (u8)(c->h[i] >> 16);
        out[4*i+2] = (u8)(c->h[i] >> 8);
        out[4*i+3] = (u8)(c->h[i]);
    }
}

static void xhgtx_buf(const void *data, u64 len, u8 out[32]) {
    xhgtx_t c;
    xhgtx_init(&c);
    xhgtx_update(&c, data, len);
    xhgtx_final(&c, out);
}

#endif /* MINIOS_XHG_TX_H */
