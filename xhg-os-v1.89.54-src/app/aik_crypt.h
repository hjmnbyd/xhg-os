/* ============================================================
 * XHG OS v1.51 — /aik.txt 静态加密层
 * 密码学零件全是 XHG 家族自研件：
 *   设备钥匙 = XHG Turbo X 哈希（kernel/xhg.h，唯一实现）派生；
 *   密钥流   = XHG-256 主线 MT19937（init_by_array 播种）。
 * 文件格式（一行纯文本，mwrite 直接能写）：
 *   XAIK1 || hex( nonce[8] || ciphertext[n] )
 *   nonce 每次加密随机取 8 字节，与设备钥匙一起播种 MT19937——
 *   同一密钥重复加密得到不同密文。
 * 防线诚实声明：设备钥匙派生自程序内固定标签，防的是
 * 「盘像被拿走/分享时密钥躺着被看走」，防不了拿到程序又肯
 * 逆向的人。真要硬保护，得靠口令或硬件——骨架期先到这。
 * ============================================================ */
#ifndef XHG_AIK_CRYPT_H
#define XHG_AIK_CRYPT_H

#include <stdint.h>
#include <string.h>

/* ---- 复用 kernel/xhg.h 的 Turbo X 哈希（先补类型） ---- */
#ifndef _MINIOS_KERNEL_TYPES
typedef unsigned char  u8;
typedef unsigned int   u32;
typedef unsigned long  u64;
#endif
#include "../kernel/xhg.h"

#define AIK_MAGIC   "XAIK1"
#define AIK_NONCE   8

/* ---- 设备钥匙：标签 → Turbo X → 32 字节（两边算出来逐位一致） ---- */
static void aik_device_key(u8 out[32]) {
    static const char label[] = "XHG-OS/AIK/device-key/v1";
    xhgtx_buf(label, sizeof(label) - 1, out);
}

/* ---- MT19937（XHG-256 主线密钥流）---- */
typedef struct { u32 mt[624]; int idx; } mt_t;

static void mt_init(mt_t *m, const u32 *key, int klen) {
    m->mt[0] = 19650218u;
    for (int i = 1; i < 624; i++)
        m->mt[i] = 1812433253u * (m->mt[i-1] ^ (m->mt[i-1] >> 30)) + (u32)i;
    int i = 1, j = 0;
    for (int k = 624 > klen ? 624 : klen; k; k--) {
        m->mt[i] = (m->mt[i] ^ ((m->mt[i-1] ^ (m->mt[i-1] >> 30)) * 1664525u))
                 + key[j] + (u32)j;
        i++; j++;
        if (i >= 624) { m->mt[0] = m->mt[623]; i = 1; }
        if (j >= klen) j = 0;
    }
    for (int k = 623; k; k--) {
        m->mt[i] = (m->mt[i] ^ ((m->mt[i-1] ^ (m->mt[i-1] >> 30)) * 1566083941u))
                 - (u32)i;
        i++;
        if (i >= 624) { m->mt[0] = m->mt[623]; i = 1; }
    }
    m->mt[0] = 0x80000000u;
    m->idx = 624;
}

static u32 mt_next(mt_t *m) {
    if (m->idx >= 624) {
        for (int k = 0; k < 624; k++) {
            u32 y = (m->mt[k] & 0x80000000u) | (m->mt[(k+1) % 624] & 0x7fffffffu);
            u32 nxt = m->mt[k] ^ (y >> 1);
            if (y & 1) nxt ^= 0x9908b0dfu;
            m->mt[k] = nxt;
        }
        m->idx = 0;
    }
    u32 y = m->mt[m->idx++];
    y ^= y >> 11;
    y ^= (y << 7) & 0x9d2c5680u;
    y ^= (y << 15) & 0xefc60000u;
    y ^= y >> 18;
    return y;
}

/* ---- 设备钥匙 + nonce 播种，密钥流 XOR ---- */
static void aik_keystream(const u8 nonce[AIK_NONCE], u8 *buf, int len) {
    u8 dk[32];
    aik_device_key(dk);
    u32 seed[10];                        /* 8 字设备钥匙 + 2 字 nonce */
    for (int i = 0; i < 8; i++)
        seed[i] = ((u32)dk[4*i] << 24) | ((u32)dk[4*i+1] << 16)
                | ((u32)dk[4*i+2] << 8) | (u32)dk[4*i+3];
    seed[8]  = ((u32)nonce[0] << 24) | ((u32)nonce[1] << 16)
             | ((u32)nonce[2] << 8)  | (u32)nonce[3];
    seed[9]  = ((u32)nonce[4] << 24) | ((u32)nonce[5] << 16)
             | ((u32)nonce[6] << 8)  | (u32)nonce[7];
    mt_t m;
    mt_init(&m, seed, 10);
    for (int off = 0; off < len; ) {
        u32 w = mt_next(&m);
        u8 blk[4] = { (u8)(w >> 24), (u8)(w >> 16), (u8)(w >> 8), (u8)w };
        for (int b = 0; b < 4 && off < len; b++) buf[off] ^= blk[b], off++;
    }
}

static int aik_hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* 加密：明文 in/len → "XAIK1"+hex(nonce||ct)，out 容量 ≥ 5 + 2*(8+len)+1 */
static int aik_encrypt(const u8 nonce[AIK_NONCE], const u8 *in, int len, char *out) {
    u8 buf[AIK_NONCE + 256];
    if (len < 0 || len > 200) return -1;
    memcpy(buf, nonce, AIK_NONCE);          /* nonce 原样落盘，不参与异或 */
    memcpy(buf + AIK_NONCE, in, (size_t)len);
    aik_keystream(nonce, buf + AIK_NONCE, len);
    memcpy(out, AIK_MAGIC, 5);
    int o = 5;
    for (int i = 0; i < AIK_NONCE + len; i++) {
        static const char hx[] = "0123456789abcdef";
        out[o++] = hx[buf[i] >> 4];
        out[o++] = hx[buf[i] & 15];
    }
    out[o] = 0;
    return o;
}

/* 解密："XAIK1..." → 明文；失败返回 -1（魔数/长度/hex 不对） */
static int aik_decrypt(const char *in, u8 *out, int outcap) {
    size_t mlen = 5;
    for (size_t i = 0; i < mlen; i++)
        if (in[i] != AIK_MAGIC[i]) return -1;
    int hlen = 0;
    while (in[mlen + hlen] && aik_hexval(in[mlen + hlen]) >= 0) hlen++;
    if (in[mlen + hlen] || hlen < AIK_NONCE * 2 || hlen % 2) return -1;
    int n = hlen / 2 - AIK_NONCE;
    if (n > outcap) return -1;
    u8 raw[256];
    for (int i = 0; i < hlen / 2; i++)
        raw[i] = (u8)((aik_hexval(in[mlen + 2*i]) << 4)
                    | aik_hexval(in[mlen + 2*i + 1]));
    aik_keystream(raw, raw + AIK_NONCE, n);   /* 原地：nonce 头 8 字节不动 */
    memcpy(out, raw + AIK_NONCE, (size_t)n);
    return n;
}

#endif /* XHG_AIK_CRYPT_H */
