/* ============================================================
 * XHG OS v1.42 — 内核 TLS 1.3 真握手（RFC 8446）
 * 选型（core2duo 无 AES-NI、无 SSE，全部纯整数运算）：
 *   群        X25519（RFC 7748，fe51 五路 51 比特肢）
 *   哈希/HKDF SHA-256 + HMAC + HKDF（RFC 5869，复用 crypto.c）
 *   AEAD      ChaCha20-Poly1305（RFC 8439，无查表、无 SIMD）
 *   密码套件  TLS_CHACHA20_POLY1305_SHA256(0x1303) 实收发
 *             （v1.42.1 起只 advertise 它——不会的套件不伸手）
 * v1.42 主线：ClientHello → ServerHello（key_share 解出对方公钥）
 *   → ECDHE → 完整密钥日程（early/handshake/master + 双向 hs/ap
 *   traffic）→ EE/Cert/CV 逐条入 transcript → 服务器 Finished
 *   HMAC 校验（对不上即握手失败）→ 客户端 Finished（握手钥匙封）
 *   → 切应用钥匙 → 加密发请求、解密收响应（NST 跳过）。
 *   v1.44 起握手后强制验签（x509.c：信任锚 + 有效期 + RSA PKCS#1 v1.5）。
 * 自测：tls13_selftest() 内置 RFC 7748/8439/5869 已知答案。
 * 宿主机联调：gcc -DTLS13_HOST_TEST 独立编译，对拍真 OpenSSL
 *   s_server（127.0.0.1:4433）。
 * ============================================================ */
#ifdef TLS13_HOST_TEST
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/time.h>
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int  u32;
typedef unsigned long u64;
/* 宿主机桩：与内核 crypto.c 同一份 FIPS 180-4 实现 */
static const u32 HOST_K[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
#define HOST_ROTR(x,n) (((x) >> (n)) | ((x) << (32 - (n))))
static void host_sha_block(u32 st[8], const u8 b[64]) {
    u32 w[64];
    for (int i = 0; i < 16; i++)
        w[i] = ((u32)b[i*4] << 24) | ((u32)b[i*4+1] << 16) |
               ((u32)b[i*4+2] << 8) | (u32)b[i*4+3];
    for (int i = 16; i < 64; i++) {
        u32 s0 = HOST_ROTR(w[i-15],7) ^ HOST_ROTR(w[i-15],18) ^ (w[i-15] >> 3);
        u32 s1 = HOST_ROTR(w[i-2],17) ^ HOST_ROTR(w[i-2],19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    u32 a=st[0],b2=st[1],c=st[2],d=st[3],e=st[4],f=st[5],g=st[6],h=st[7];
    for (int i = 0; i < 64; i++) {
        u32 S1 = HOST_ROTR(e,6) ^ HOST_ROTR(e,11) ^ HOST_ROTR(e,25);
        u32 ch = (e & f) ^ (~e & g);
        u32 t1 = h + S1 + ch + HOST_K[i] + w[i];
        u32 S0 = HOST_ROTR(a,2) ^ HOST_ROTR(a,13) ^ HOST_ROTR(a,22);
        u32 mj = (a & b2) ^ (a & c) ^ (b2 & c);
        u32 t2 = S0 + mj;
        h=g; g=f; f=e; e=d+t1; d=c; c=b2; b2=a; a=t1+t2;
    }
    st[0]+=a; st[1]+=b2; st[2]+=c; st[3]+=d; st[4]+=e; st[5]+=f; st[6]+=g; st[7]+=h;
}
static void sha256(const u8 *data, u32 len, u8 digest[32]) {
    u32 st[8] = { 0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
                  0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19 };
    u8 tail[128];
    u32 full = len / 64;
    for (u32 i = 0; i < full; i++) host_sha_block(st, data + i*64);
    u32 rem = len - full*64;
    for (u32 i = 0; i < rem; i++) tail[i] = data[full*64+i];
    tail[rem] = 0x80;
    u32 padded = (rem + 1 <= 56) ? 64 : 128;
    for (u32 i = rem+1; i < padded; i++) tail[i] = 0;
    u64 bits = (u64)len * 8;
    for (int i = 0; i < 8; i++) tail[padded-1-i] = (u8)(bits >> (8*i));
    host_sha_block(st, tail);
    if (padded == 128) host_sha_block(st, tail + 64);
    for (int i = 0; i < 8; i++) {
        digest[i*4] = (u8)(st[i] >> 24); digest[i*4+1] = (u8)(st[i] >> 16);
        digest[i*4+2] = (u8)(st[i] >> 8); digest[i*4+3] = (u8)st[i];
    }
}
#else
#include "kernel.h"
#define tls13_sha_block sha256_block   /* 内核侧由 crypto.c 导出 */
#define tls13_malloc kmalloc
#define tls13_free kfree
#endif
#ifdef TLS13_HOST_TEST
#define tls13_sha_block host_sha_block
#define tls13_malloc malloc
#define tls13_free free
#endif

/* ---- 增量 SHA-256：transcript 滚动哈希（v1.42 根因⑥） ----
 * 之前 transcript 是 8192 字节定长缓冲，超限静默截断——example.com
 * 一条证书消息就 8332 字节，尾部被切掉后服务器 Finished 必然对不上
 * （自签小证书链的对拍永远碰不到这堵墙）。改为只存 SHA-256 中间
 * 状态，任意长度都不丢字节，还省下 8KB BSS。 */
typedef struct {
    u32 st[8];
    u64 total;          /* 已喂入总字节数 */
    u8  buf[64];        /* 不足一块的尾巴 */
    u32 blen;
} sha256_inc;

static void sha256_inc_init(sha256_inc *s) {
    s->st[0] = 0x6a09e667; s->st[1] = 0xbb67ae85;
    s->st[2] = 0x3c6ef372; s->st[3] = 0xa54ff53a;
    s->st[4] = 0x510e527f; s->st[5] = 0x9b05688c;
    s->st[6] = 0x1f83d9ab; s->st[7] = 0x5be0cd19;
    s->total = 0;
    s->blen = 0;
}

static void sha256_inc_update(sha256_inc *s, const u8 *d, u32 n) {
    s->total += n;
    while (n) {
        if (s->blen == 0 && n >= 64) {
            tls13_sha_block(s->st, d);
            d += 64; n -= 64;
        } else {
            u32 take = 64 - s->blen;
            if (take > n) take = n;
            for (u32 i = 0; i < take; i++) s->buf[s->blen + i] = d[i];
            s->blen += take; d += take; n -= take;
            if (s->blen == 64) {
                tls13_sha_block(s->st, s->buf);
                s->blen = 0;
            }
        }
    }
}

/* 收尾不破坏状态（transcript_hash 要多次取当前哈希），由调用方拷贝 */
static void sha256_inc_final(sha256_inc *s, u8 out[32]) {
    u8 blk[128];
    u32 padded = (s->blen + 1 <= 56) ? 64 : 128;
    for (u32 i = 0; i < s->blen; i++) blk[i] = s->buf[i];
    blk[s->blen] = 0x80;
    for (u32 i = s->blen + 1; i < padded; i++) blk[i] = 0;
    u64 bits = s->total << 3;
    for (int i = 0; i < 8; i++) blk[padded - 1 - i] = (u8)(bits >> (8 * i));
    tls13_sha_block(s->st, blk);
    if (padded == 128) tls13_sha_block(s->st, blk + 64);
    for (int i = 0; i < 8; i++) {
        out[i*4]   = (u8)(s->st[i] >> 24);
        out[i*4+1] = (u8)(s->st[i] >> 16);
        out[i*4+2] = (u8)(s->st[i] >> 8);
        out[i*4+3] = (u8)s->st[i];
    }
}

typedef unsigned __int128 u128;

#define TLS13_OK        0
#define TLS13_E_TCP     (-1)   /* TCP 连不上/断线 */
#define TLS13_E_PARSE   (-2)   /* 报文解析不合预期 */
#define TLS13_E_HRR     (-3)   /* HelloRetryRequest（骨架不支持） */
#define TLS13_E_FINISHED (-4)  /* 服务器 Finished 校验不符 */
#define TLS13_E_AEAD    (-5)   /* 记录解密失败（tag 不符） */
#define TLS13_E_INTERNAL (-6)
#define TLS13_E_DNS     (-7)   /* v1.43：域名解析失败 */
#define TLS13_E_CERT    (-8)   /* v1.44：证书验签失败/过期/未收到 */
#define TLS13_E_HOST    (-9)   /* v1.46：证书与连接主机名不符（SAN 核对） */
#define TLS13_E_SINK    (-10)  /* v1.50：流式落盘回调失败（盘满/写坏） */

/* ---- v1.50：流式落盘钩子（仅内核构建） ----
 * 挂上后，应用数据期的 HTTP 正文（空行之后）边收边交给 sink，
 * resp 缓冲只留头部——64KB 的坑位装得下任意长的正文。
 * 不挂 = 老行为（全部攒进 resp，满即停）。 */
static int (*stream_sink)(void *ctx, const u8 *data, u32 len);
static void *stream_sink_ctx;
void tls13_set_sink(int (*fn)(void *, const u8 *, u32), void *ctx) {
    stream_sink = fn;
    stream_sink_ctx = ctx;
}

/* ============ 1. HMAC-SHA-256 + HKDF（RFC 5869） ============ */

static void hmac_sha256(const u8 *key, u32 klen, const u8 *msg, u32 mlen,
                        u8 out[32]) {
    u8 k[64], ipad[64+128], opad[64+32];
    u8 inner[32];
    for (int i = 0; i < 64; i++) k[i] = (i < (int)klen) ? key[i] : 0;
    for (int i = 0; i < 64; i++) { ipad[i] = k[i]^0x36; opad[i] = k[i]^0x5c; }
    /* 消息须 <= 128 字节（本骨架最长是 transcript 拼块，够用） */
    if (mlen > 128) mlen = 128;
    for (u32 i = 0; i < mlen; i++) ipad[64+i] = msg[i];
    sha256(ipad, 64+mlen, inner);
    for (int i = 0; i < 32; i++) opad[64+i] = inner[i];
    sha256(opad, 96, out);
}

static void hkdf_extract(const u8 *salt, u32 slen, const u8 *ikm, u32 ilen,
                         u8 prk[32]) {
    hmac_sha256(salt, slen, ikm, ilen, prk);
}

/* out 最多 255*32 字节；本骨架只用 32 字节输出 */
static void hkdf_expand(const u8 prk[32], const u8 *info, u32 ilen,
                        u8 *out, u32 olen) {
    u8 t[32];
    u32 made = 0;
    u8 counter = 1;
    while (made < olen) {
        u8 buf[192];
        u32 n = 0;
        if (made) for (int i = 0; i < 32; i++) buf[n++] = t[i];  /* RFC 5869: T(n-1) || info || counter */
        for (u32 i = 0; i < ilen && n < 150; i++) buf[n++] = info[i];
        buf[n++] = counter++;
        hmac_sha256(prk, 32, buf, n, t);
        u32 take = (olen - made < 32) ? olen - made : 32;
        for (u32 i = 0; i < take; i++) out[made++] = t[i];
    }
}

/* RFC 8446 §7.1：HKDF-Expand-Label(secret, label, context, len) */
static void hkdf_expand_label(const u8 secret[32], const char *label,
                              const u8 *ctx, u32 clen, u8 *out, u32 olen) {
    u8 info[128];
    u32 llen = 0;
    while (label[llen]) llen++;
    u32 hlen = 6 + llen;
    u32 n = 0;
    info[n++] = (u8)((olen >> 8) & 0xff);
    info[n++] = (u8)(olen & 0xff);
    info[n++] = (u8)hlen;
    info[n++] = 't'; info[n++] = 'l'; info[n++] = 's'; info[n++] = '1';
    info[n++] = '3'; info[n++] = ' ';
    for (u32 i = 0; i < llen; i++) info[n++] = (u8)label[i];
    info[n++] = (u8)clen;                    /* context 是 <0..255> 向量，带 1 字节长度 */
    for (u32 i = 0; i < clen && n < 120; i++) info[n++] = ctx[i];
    hkdf_expand(secret, info, n, out, olen);
}

static void derive_secret(const u8 secret[32], const char *label,
                          const u8 th[32], u8 out[32]) {
    hkdf_expand_label(secret, label, th, 32, out, 32);
}

/* ============ 2. X25519（RFC 7748，fe51 实现） ============ */

#define FE51_MASK ((1ULL << 51) - 1)

typedef struct { u64 l[5]; } fe51v;

static void fe51_one(fe51v *r) {
    r->l[0] = 1; r->l[1] = r->l[2] = r->l[3] = r->l[4] = 0;
}

static void fe51_zero(fe51v *r) {
    r->l[0] = r->l[1] = r->l[2] = r->l[3] = r->l[4] = 0;
}

static void fe51_add(fe51v *r, const fe51v *a, const fe51v *b) {
    for (int i = 0; i < 5; i++) r->l[i] = a->l[i] + b->l[i];
}

/* 减法 = a + 2p - b（肢内不借位，2p 肢常数） */
static void fe51_sub(fe51v *r, const fe51v *a, const fe51v *b) {
    r->l[0] = a->l[0] + 0xFFFFFFFFFFFDAULL - b->l[0];
    r->l[1] = a->l[1] + 0xFFFFFFFFFFFFEULL - b->l[1];
    r->l[2] = a->l[2] + 0xFFFFFFFFFFFFEULL - b->l[2];
    r->l[3] = a->l[3] + 0xFFFFFFFFFFFFEULL - b->l[3];
    r->l[4] = a->l[4] + 0xFFFFFFFFFFFFEULL - b->l[4];
}

static void fe51_mul(fe51v *r, const fe51v *a, const fe51v *b) {
    u64 a0=a->l[0],a1=a->l[1],a2=a->l[2],a3=a->l[3],a4=a->l[4];
    u64 b0=b->l[0],b1=b->l[1],b2=b->l[2],b3=b->l[3],b4=b->l[4];
    u64 b1_19=b1*19, b2_19=b2*19, b3_19=b3*19, b4_19=b4*19;
    u128 t;
    u64 r0,r1,r2,r3,r4,c;
    t  = (u128)a0*b0 + (u128)a1*b4_19 + (u128)a2*b3_19 + (u128)a3*b2_19 + (u128)a4*b1_19;
    r0 = (u64)t & FE51_MASK; c = (u64)(t >> 51);
    t  = (u128)a0*b1 + (u128)a1*b0 + (u128)a2*b4_19 + (u128)a3*b3_19 + (u128)a4*b2_19;
    t += c;
    r1 = (u64)t & FE51_MASK; c = (u64)(t >> 51);
    t  = (u128)a0*b2 + (u128)a1*b1 + (u128)a2*b0 + (u128)a3*b4_19 + (u128)a4*b3_19;
    t += c;
    r2 = (u64)t & FE51_MASK; c = (u64)(t >> 51);
    t  = (u128)a0*b3 + (u128)a1*b2 + (u128)a2*b1 + (u128)a3*b0 + (u128)a4*b4_19;
    t += c;
    r3 = (u64)t & FE51_MASK; c = (u64)(t >> 51);
    t  = (u128)a0*b4 + (u128)a1*b3 + (u128)a2*b2 + (u128)a3*b1 + (u128)a4*b0;
    t += c;
    r4 = (u64)t & FE51_MASK; c = (u64)(t >> 51);
    r0 += 19 * c;
    c = r0 >> 51; r0 &= FE51_MASK; r1 += c;
    r->l[0]=r0; r->l[1]=r1; r->l[2]=r2; r->l[3]=r3; r->l[4]=r4;
}

static void fe51_sqr(fe51v *r, const fe51v *a) { fe51_mul(r, a, a); }

/* 乘小常数 121665（a24 = (A-2)/4，A = 486662） */
static void fe51_mul121665(fe51v *r, const fe51v *a) {
    u128 t;
    u64 c;
    t = (u128)a->l[0] * 121665; r->l[0] = (u64)t & FE51_MASK; c = (u64)(t >> 51);
    t = (u128)a->l[1] * 121665 + c; r->l[1] = (u64)t & FE51_MASK; c = (u64)(t >> 51);
    t = (u128)a->l[2] * 121665 + c; r->l[2] = (u64)t & FE51_MASK; c = (u64)(t >> 51);
    t = (u128)a->l[3] * 121665 + c; r->l[3] = (u64)t & FE51_MASK; c = (u64)(t >> 51);
    t = (u128)a->l[4] * 121665 + c; r->l[4] = (u64)t & FE51_MASK; c = (u64)(t >> 51);
    r->l[0] += 19 * c;
    c = r->l[0] >> 51; r->l[0] &= FE51_MASK; r->l[1] += c;
}

static void fe51_cswap(int swap, fe51v *a, fe51v *b) {
    u64 m = (u64)(-(long)swap);   /* 全 64 位：mul 输出肢可超 51 位，必须整体交换 */
    for (int i = 0; i < 5; i++) {
        u64 t = m & (a->l[i] ^ b->l[i]);
        a->l[i] ^= t; b->l[i] ^= t;
    }
}

/* z^(p-2)：p-2 = 2^255-21，逐位平方乘（骨架直白优先，256 次平方） */
static void fe51_invert(fe51v *r, const fe51v *z) {
    static const u8 exp[32] = {   /* 2^255-21 小端 */
        0xeb,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
        0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
        0xff,0xff,0xff,0x7f
    };
    fe51v acc;
    fe51_one(&acc);
    for (int i = 255; i >= 0; i--) {
        fe51_sqr(&acc, &acc);
        if ((exp[i >> 3] >> (i & 7)) & 1) fe51_mul(&acc, &acc, z);
    }
    *r = acc;
}

/* 32 字节小端 → 5 路 51 比特肢（最高位清零，RFC 7748 decodeUCoordinate） */
static void fe51_from_bytes(fe51v *r, const u8 in[32]) {
    u64 v0,v1,v2,v3;
    v0 = 0; for (int i = 7; i >= 0; i--) v0 = (v0 << 8) | in[i];
    v1 = 0; for (int i = 15; i >= 8; i--) v1 = (v1 << 8) | in[i];
    v2 = 0; for (int i = 23; i >= 16; i--) v2 = (v2 << 8) | in[i];
    v3 = 0; for (int i = 31; i >= 24; i--) v3 = (v3 << 8) | in[i];
    v3 &= 0x7fffffffffffffffULL;
    r->l[0] =  v0                    & FE51_MASK;
    r->l[1] = (v0 >> 51 | v1 << 13)  & FE51_MASK;
    r->l[2] = (v1 >> 38 | v2 << 26)  & FE51_MASK;
    r->l[3] = (v2 >> 25 | v3 << 39)  & FE51_MASK;
    r->l[4] = (v3 >> 12)             & FE51_MASK;
}

static void fe51_to_bytes(u8 out[32], const fe51v *a) {
    fe51v t = *a;
    u64 v[5], d[5];
    long borrow = 0;
    /* 先 carry 归一，再试减 p（p 肢 = 0x7FFFFFED, 0x7FFFFFFFFFFFF ×4） */
    u64 c;
    c = t.l[0] >> 51; t.l[0] &= FE51_MASK; t.l[1] += c;
    c = t.l[1] >> 51; t.l[1] &= FE51_MASK; t.l[2] += c;
    c = t.l[2] >> 51; t.l[2] &= FE51_MASK; t.l[3] += c;
    c = t.l[3] >> 51; t.l[3] &= FE51_MASK; t.l[4] += c;
    c = t.l[4] >> 51; t.l[4] &= FE51_MASK; t.l[0] += 19 * c;
    c = t.l[0] >> 51; t.l[0] &= FE51_MASK; t.l[1] += c;
    static const u64 P[5] = { 0x7FFFFFEDULL, 0x7FFFFFFFFFFFFULL,
                              0x7FFFFFFFFFFFFULL, 0x7FFFFFFFFFFFFULL,
                              0x7FFFFFFFFFFFFULL };
    for (int i = 0; i < 5; i++) v[i] = t.l[i];
    for (int i = 0; i < 5; i++) {
        long s = (long)v[i] - (long)P[i] - borrow;
        borrow = (s < 0) ? 1 : 0;
        d[i] = (u64)s;
    }
    u64 *src = borrow ? v : d;      /* 减得动说明原值 >= p，用差 */
    u64 g0 =  src[0]        | (src[1] << 51);
    u64 g1 = (src[1] >> 13) | (src[2] << 38);
    u64 g2 = (src[2] >> 26) | (src[3] << 25);
    u64 g3 = (src[3] >> 39) | (src[4] << 12);
    for (int i = 0; i < 8; i++)  out[i]    = (u8)(g0 >> (8*i));
    for (int i = 0; i < 8; i++)  out[8+i]  = (u8)(g1 >> (8*i));
    for (int i = 0; i < 8; i++)  out[16+i] = (u8)(g2 >> (8*i));
    for (int i = 0; i < 8; i++)  out[24+i] = (u8)(g3 >> (8*i));
}

/* RFC 7748 §5 Montgomery 阶梯 */
static const u8 X25519_BASE[32] = { 9 };  /* 其余全 0 */

static void x25519(u8 out[32], const u8 scalar[32], const u8 point[32]) {
    u8 k[32], u[32];
    for (int i = 0; i < 32; i++) { k[i] = scalar[i]; u[i] = point[i]; }
    k[0] &= 248; k[31] &= 127; k[31] |= 64;

    fe51v x1, x2, z2, x3, z3, a, aa, b, bb, e, c, d, da, cb, t0, t1;
    fe51_from_bytes(&x1, u);
    fe51_one(&x2); fe51_zero(&z2);
    x3 = x1; fe51_one(&z3);
    int swap = 0;
    for (int t = 254; t >= 0; t--) {
        int kt = (k[t >> 3] >> (t & 7)) & 1;
        swap ^= kt;
        fe51_cswap(swap, &x2, &x3);
        fe51_cswap(swap, &z2, &z3);
        swap = kt;
        fe51_add(&a, &x2, &z2);
        fe51_sqr(&aa, &a);
        fe51_sub(&b, &x2, &z2);
        fe51_sqr(&bb, &b);
        fe51_sub(&e, &aa, &bb);
        fe51_add(&c, &x3, &z3);
        fe51_sub(&d, &x3, &z3);
        fe51_mul(&da, &d, &a);
        fe51_mul(&cb, &c, &b);
        fe51_add(&t0, &da, &cb);
        fe51_sqr(&x3, &t0);
        fe51_sub(&t1, &da, &cb);
        fe51_sqr(&t1, &t1);
        fe51_mul(&z3, &x1, &t1);
        fe51_mul(&x2, &aa, &bb);
        fe51_mul121665(&t0, &e);
        fe51_add(&t0, &aa, &t0);
        fe51_mul(&z2, &e, &t0);
    }
    fe51_cswap(swap, &x2, &x3);
    fe51_cswap(swap, &z2, &z3);
    fe51_invert(&t0, &z2);
    fe51_mul(&t1, &x2, &t0);
    fe51_to_bytes(out, &t1);
}

/* ============ 3. ChaCha20（RFC 8439） ============ */

#define CHACHA_ROTL(x, n) (((x) << (n)) | ((x) >> (32 - (n))))

static void chacha_quarter(u32 *a, u32 *b, u32 *c, u32 *d) {
    *a += *b; *d ^= *a; *d = CHACHA_ROTL(*d, 16);
    *c += *d; *b ^= *c; *b = CHACHA_ROTL(*b, 12);
    *a += *b; *d ^= *a; *d = CHACHA_ROTL(*d, 8);
    *c += *d; *b ^= *c; *b = CHACHA_ROTL(*b, 7);
}

static void chacha_block(const u8 key[32], u32 counter, const u8 nonce[12],
                         u8 out[64]) {
    u32 s[16], w[16];
    static const u8 SIG[16] = "expand 32-byte k";
    for (int i = 0; i < 4; i++)
        s[i] = SIG[i*4] | (SIG[i*4+1] << 8) | (SIG[i*4+2] << 16) | ((u32)SIG[i*4+3] << 24);
    for (int i = 0; i < 8; i++)
        s[4+i] = key[i*4] | (key[i*4+1] << 8) | (key[i*4+2] << 16) | ((u32)key[i*4+3] << 24);
    s[12] = counter;
    for (int i = 0; i < 3; i++)
        s[13+i] = nonce[i*4] | (nonce[i*4+1] << 8) | (nonce[i*4+2] << 16) | ((u32)nonce[i*4+3] << 24);
    for (int i = 0; i < 16; i++) w[i] = s[i];
    for (int i = 0; i < 10; i++) {
        chacha_quarter(&w[0], &w[4], &w[8],  &w[12]);
        chacha_quarter(&w[1], &w[5], &w[9],  &w[13]);
        chacha_quarter(&w[2], &w[6], &w[10], &w[14]);
        chacha_quarter(&w[3], &w[7], &w[11], &w[15]);
        chacha_quarter(&w[0], &w[5], &w[10], &w[15]);
        chacha_quarter(&w[1], &w[6], &w[11], &w[12]);
        chacha_quarter(&w[2], &w[7], &w[8],  &w[13]);
        chacha_quarter(&w[3], &w[4], &w[9],  &w[14]);
    }
    for (int i = 0; i < 16; i++) {
        u32 v = w[i] + s[i];
        out[i*4]   = (u8)v; out[i*4+1] = (u8)(v >> 8);
        out[i*4+2] = (u8)(v >> 16); out[i*4+3] = (u8)(v >> 24);
    }
}

static void chacha_xor(const u8 key[32], u32 counter, const u8 nonce[12],
                       const u8 *in, u8 *out, u32 len) {
    u8 ks[64];
    u32 off = 0, ctr = counter;
    while (off < len) {
        chacha_block(key, ctr++, nonce, ks);
        u32 take = (len - off < 64) ? len - off : 64;
        for (u32 i = 0; i < take; i++) out[off+i] = in[off+i] ^ ks[i];
        off += take;
    }
}

/* ============ 4. Poly1305（RFC 8439，26 比特肢流式） ============ */

typedef struct {
    u32 h[5];      /* 累加器，26 比特肢（吸收后可到 2^27 级） */
    u32 r[5];      /* 已 clamp 的密钥 */
    u8  buf[16];
    u32 blen;
} poly1305_ctx;

static void poly_calc(u32 h[5], const u32 r[5]) {
    /* h * r mod 2^130-5；h 肢 < 2^27+4，r 肢 < 2^26，五项和 < 2^56，u64 够 */
    u64 d0,d1,d2,d3,d4;
    u32 r0=r[0],r1=r[1],r2=r[2],r3=r[3],r4=r[4];
    u32 s1=r1*5, s2=r2*5, s3=r3*5, s4=r4*5;
    u32 a0=h[0],a1=h[1],a2=h[2],a3=h[3],a4=h[4];
    d0 = (u64)a0*r0 + (u64)a1*s4 + (u64)a2*s3 + (u64)a3*s2 + (u64)a4*s1;
    d1 = (u64)a0*r1 + (u64)a1*r0 + (u64)a2*s4 + (u64)a3*s3 + (u64)a4*s2;
    d2 = (u64)a0*r2 + (u64)a1*r1 + (u64)a2*r0 + (u64)a3*s4 + (u64)a4*s3;
    d3 = (u64)a0*r3 + (u64)a1*r2 + (u64)a2*r1 + (u64)a3*r0 + (u64)a4*s4;
    d4 = (u64)a0*r4 + (u64)a1*r3 + (u64)a2*r2 + (u64)a3*r1 + (u64)a4*r0;
    u64 c;
    c = d0 >> 26; d0 &= 0x3ffffff; d1 += c;
    c = d1 >> 26; d1 &= 0x3ffffff; d2 += c;
    c = d2 >> 26; d2 &= 0x3ffffff; d3 += c;
    c = d3 >> 26; d3 &= 0x3ffffff; d4 += c;
    c = d4 >> 26; d4 &= 0x3ffffff; d0 += c * 5;
    c = d0 >> 26; d0 &= 0x3ffffff; d1 += c;
    h[0]=(u32)d0; h[1]=(u32)d1; h[2]=(u32)d2; h[3]=(u32)d3; h[4]=(u32)d4;
}

/* 把 16 字节块拆成 26 比特肢加进 h；hi=满块的 2^128 补位比特（limb4 bit24），末尾不满块传 0 */
static void poly_absorb_block(poly1305_ctx *ctx, const u8 blk[16], u32 hi) {
    u32 t0,t1,t2,t3;
    t0 = blk[0] | (blk[1] << 8) | ((u32)blk[2] << 16) | ((u32)blk[3] << 24);
    t1 = blk[4] | (blk[5] << 8) | ((u32)blk[6] << 16) | ((u32)blk[7] << 24);
    t2 = blk[8] | (blk[9] << 8) | ((u32)blk[10] << 16) | ((u32)blk[11] << 24);
    t3 = blk[12] | (blk[13] << 8) | ((u32)blk[14] << 16) | ((u32)blk[15] << 24);
    ctx->h[0] +=  t0                    & 0x3ffffff;
    ctx->h[1] += (t0 >> 26 | t1 << 6)   & 0x3ffffff;
    ctx->h[2] += (t1 >> 20 | t2 << 12)  & 0x3ffffff;
    ctx->h[3] += (t2 >> 14 | t3 << 18)  & 0x3ffffff;
    ctx->h[4] += ((t3 >> 8) & 0x3ffffff) + hi;   /* 补位比特：满块在 bit128 */
    poly_calc(ctx->h, ctx->r);
}

static void poly_init(poly1305_ctx *ctx, const u8 key[32]) {
    /* r = key[0..15]，clamp 掩码 0x0ffffffc0ffffffc0ffffffc0fffffff 的小端字节序列 */
    static const u8 mask[16] = {
        0xff,0xff,0xff,0x0f, 0xfc,0xff,0xff,0x0f,
        0xfc,0xff,0xff,0x0f, 0xfc,0xff,0xff,0x0f };
    u8 rb[16];
    for (int i = 0; i < 16; i++) rb[i] = key[i] & mask[i];
    u32 t0,t1,t2,t3;
    t0 = rb[0] | (rb[1] << 8) | ((u32)rb[2] << 16) | ((u32)rb[3] << 24);
    t1 = rb[4] | (rb[5] << 8) | ((u32)rb[6] << 16) | ((u32)rb[7] << 24);
    t2 = rb[8] | (rb[9] << 8) | ((u32)rb[10] << 16) | ((u32)rb[11] << 24);
    t3 = rb[12] | (rb[13] << 8) | ((u32)rb[14] << 16) | ((u32)rb[15] << 24);
    ctx->r[0] =  t0                    & 0x3ffffff;
    ctx->r[1] = (t0 >> 26 | t1 << 6)   & 0x3ffffff;
    ctx->r[2] = (t1 >> 20 | t2 << 12)  & 0x3ffffff;
    ctx->r[3] = (t2 >> 14 | t3 << 18)  & 0x3ffffff;
    ctx->r[4] = (t3 >> 8)              & 0x00ffffff;
    for (int i = 0; i < 5; i++) ctx->h[i] = 0;
    ctx->blen = 0;
}

static void poly_update(poly1305_ctx *ctx, const u8 *msg, u32 len) {
    if (ctx->blen) {
        u32 take = (16 - ctx->blen < len) ? 16 - ctx->blen : len;
        for (u32 i = 0; i < take; i++) ctx->buf[ctx->blen + i] = msg[i];
        ctx->blen += take; msg += take; len -= take;
        if (ctx->blen == 16) {
            poly_absorb_block(ctx, ctx->buf, 0x1000000u);
            ctx->blen = 0;
        }
    }
    while (len >= 16) {
        poly_absorb_block(ctx, msg, 0x1000000u);
        msg += 16; len -= 16;
    }
    if (len) {
        for (u32 i = 0; i < len; i++) ctx->buf[i] = msg[i];
        ctx->blen = len;
    }
}

/* s（key[16..31]）在最终归约时由调用方传回 */
static void poly_final_key(poly1305_ctx *ctx, const u8 key[32], u8 tag[16]) {
    if (ctx->blen) {
        u8 blk[16];
        for (int i = 0; i < 16; i++) blk[i] = (i < (int)ctx->blen) ? ctx->buf[i] : 0;
        blk[ctx->blen] = 1;
        poly_absorb_block(ctx, blk, 0);   /* 末尾不满块：补位比特已在 blk 内 */
        ctx->blen = 0;
    }
    static const u32 P[5] = { 0x3fffffbU, 0x3ffffffU, 0x3ffffffU,
                              0x3ffffffU, 0x3ffffffU };
    u32 f[5];
    long borrow = 0;
    for (int i = 0; i < 5; i++) {
        long s = (long)ctx->h[i] - (long)P[i] - borrow;
        borrow = (s < 0) ? 1 : 0;
        f[i] = (u32)s;
    }
    u32 m = (u32)(-(long)borrow);
    for (int i = 0; i < 5; i++) f[i] = (f[i] & ~m) | (ctx->h[i] & m);
    u64 hv0 = (u64)f[0] | ((u64)f[1] << 26) | ((u64)f[2] << 52);
    u64 hv1 = (u64)(f[2] >> 12) | ((u64)f[3] << 14) | ((u64)f[4] << 40);
    u64 sv0 = 0, sv1 = 0;
    for (int i = 7; i >= 0; i--)  sv0 = (sv0 << 8) | key[16+i];
    for (int i = 15; i >= 8; i--) sv1 = (sv1 << 8) | key[16+i];
    u64 o0 = hv0 + sv0;
    u64 o1 = hv1 + sv1 + (o0 < hv0 ? 1 : 0);
    for (int i = 0; i < 8; i++) tag[i]   = (u8)(o0 >> (8*i));
    for (int i = 0; i < 8; i++) tag[8+i] = (u8)(o1 >> (8*i));
}

static void poly1305(const u8 key[32], const u8 *msg, u32 len, u8 tag[16]) {
    poly1305_ctx ctx;
    poly_init(&ctx, key);
    poly_update(&ctx, msg, len);
    poly_final_key(&ctx, key, tag);
}

/* ============ 5. AEAD ChaCha20-Poly1305（RFC 8439 §2.8） ============ */

/* MAC 输入 = aad || pad16 || ct || pad16 || aadlen(8B LE) || ctlen(8B LE) */
static void aead_mac(u8 tag[16], const u8 key[32], const u8 nonce[12],
                     const u8 *aad, u32 aadlen, const u8 *ct, u32 ctlen) {
    u8 pk[64];                              /* chacha_block 整块输出 64B，poly 只用前 32B */
    chacha_block(key, 0, nonce, pk);        /* poly key = chacha(0) */
    poly1305_ctx ctx;
    poly_init(&ctx, pk);
    poly_update(&ctx, aad, aadlen);
    {
        u8 pad[16] = {0};
        u32 rem = aadlen & 15;
        if (rem) poly_update(&ctx, pad, 16 - rem);
    }
    poly_update(&ctx, ct, ctlen);
    {
        u8 pad[16] = {0};
        u32 rem = ctlen & 15;
        if (rem) poly_update(&ctx, pad, 16 - rem);
    }
    u8 lb[16] = {0};
    lb[0] = (u8)aadlen;          lb[1] = (u8)(aadlen >> 8);
    lb[2] = (u8)(aadlen >> 16);  lb[3] = (u8)(aadlen >> 24);
    lb[8] = (u8)ctlen;           lb[9] = (u8)(ctlen >> 8);
    lb[10] = (u8)(ctlen >> 16);  lb[11] = (u8)(ctlen >> 24);
    poly_update(&ctx, lb, 16);
    poly_final_key(&ctx, pk, tag);
}

static void aead_keyiv(const u8 secret[32], u8 key[32], u8 iv[12]) {
    hkdf_expand_label(secret, "key", (const u8 *)"", 0, key, 32);
    hkdf_expand_label(secret, "iv",  (const u8 *)"", 0, iv, 12);
}

/* ============ 6. TLS 1.3 记录层 + 握手状态机 ============ */

/* 临时密钥来源（骨架）：RTC 墙钟 + 系统滴答 + 栈地址搅 XHG 哈希，
   不是密码学级熵，骨架联调够用，TODO 换硬件熵源 */
static void tls13_rand32(u8 out[32]) {
#ifdef TLS13_HOST_TEST
    for (int i = 0; i < 32; i++) out[i] = (u8)(i * 7 + 1);
#else
    u8 seed[64];
    u64 wall = rtc_wall_secs();
    u32 tick = sys_ticks;
    u64 sp = (u64)&seed;
    for (int i = 0; i < 8; i++) seed[i]    = (u8)(wall >> (8*i));
    for (int i = 0; i < 4; i++) seed[8+i]  = (u8)(tick >> (8*i));
    for (int i = 0; i < 8; i++) seed[12+i] = (u8)(sp >> (8*i));
    for (int i = 0; i < 32; i++) seed[20+i] = (u8)(seed[i] + i);
    sha256(seed, 52, out);
#endif
}

/* 一次性握手现场（静态，单连接） */
typedef struct {
    int  state;              /* 状态机 */
    int  phase;              /* 0=握手钥匙，1=应用钥匙（v1.42） */
    u8   eph_priv[32];       /* 本端临时私钥 */
    u8   eph_pub[32];
    u8   client_hs_key[32], client_hs_iv[12];
    u8   server_hs_key[32], server_hs_iv[12];
    u8   client_ap_key[32], client_ap_iv[12];
    u8   server_ap_key[32], server_ap_iv[12];
    u8   hs_secret[32];      /* handshake secret（算 master 用） */
    u8   c_hs_sec[32], s_hs_sec[32];     /* 双向 hs traffic secret */
    u64  client_seq, server_seq;
    sha256_inc tr;       /* transcript 滚动哈希（v1.42 根因⑥：不再存原文） */
    u8   cipher;             /* 0x03=chacha */
    /* v1.51：会话恢复现场 */
    u8   resumed;            /* 服务器在 SH 里点了我们的 PSK 身份 */
    u8   psk[32];            /* 恢复用 PSK（来自上次的 NST） */
    u8   res_master[32];     /* resumption master secret（收到 NST 后算新 PSK） */
    u8   have_rms;           /* res_master 已算好 */
} tls13_conn;

/* 状态机（RFC 8446 §附录 A 客户端主线） */
#define ST_INIT      0
#define ST_HELLO_SENT 1
#define ST_WAIT_SH   2
#define ST_WAIT_EE   3
#define ST_WAIT_CERT 4
#define ST_WAIT_CV   5
#define ST_WAIT_FIN  6
#define ST_CONNECTED 7

static const char *st_name(int s) {
    switch (s) {
    case ST_INIT: return "init";
    case ST_HELLO_SENT: return "hello_sent";
    case ST_WAIT_SH: return "wait_sh";
    case ST_WAIT_EE: return "wait_ee";
    case ST_WAIT_CERT: return "wait_cert";
    case ST_WAIT_CV: return "wait_cv";
    case ST_WAIT_FIN: return "wait_fin";
    case ST_CONNECTED: return "connected";
    }
    return "?";
}

static void transcript_update(tls13_conn *c, const u8 *data, u32 len) {
    sha256_inc_update(&c->tr, data, len);
}

static void transcript_hash(tls13_conn *c, u8 out[32]) {
    sha256_inc tmp = c->tr;      /* 拷贝后收尾，不破坏进行中的状态 */
    sha256_inc_final(&tmp, out);
}

/* --- ClientHello 组装 --- */
/* PSK 恢复参数（build_client_hello 用，宿主机构建也能编） */
typedef struct {
    const u8 *ticket;
    u32 tlen;
    u32 age_add;
    u64 born;
    const u8 *psk;
} tls13_psk;

static void xzero(u8 *d, u32 n);

static u32 build_client_hello(tls13_conn *c, u8 *out, u32 cap,
                              const char *sni, const tls13_psk *psk) {
    u8 rand32[32], sid[32];
    tls13_rand32(rand32);
    tls13_rand32(sid);
    x25519(c->eph_pub, c->eph_priv, X25519_BASE);

    u32 n = 0;
    out[n++] = 0x16; out[n++] = 0x03; out[n++] = 0x01;      /* 握手记录头 */
    u32 rec_len_pos = n; n += 2;                            /* 记录长度回填 */
    out[n++] = 0x01;                                        /* ClientHello */
    u32 hs_len_pos = n; n += 3;                             /* 握手长度回填 */
    out[n++] = 0x03; out[n++] = 0x03;                       /* legacy ver */
    for (int i = 0; i < 32; i++) out[n++] = rand32[i];
    out[n++] = 32;                                          /* legacy session id */
    for (int i = 0; i < 32; i++) out[n++] = sid[i];
    out[n++] = 0x00; out[n++] = 2;                          /* 密码套件 */
    /* v1.42.1：只 advertise 真会算的 ChaCha20。原先多挂了个 AES-128-GCM
     * 「装门面」，真实服务器按自己偏好挑了 0x1301，内核只能干瞪眼报
     * PARSE——协议礼仪：不会的别伸手。 */
    out[n++] = 0x13; out[n++] = 0x03;                       /* ChaCha20 */
    out[n++] = 0x01; out[n++] = 0x00;                       /* compression */

    u32 ext_len_pos = n; n += 2;                            /* 扩展长度回填 */
    /* server_name（有域名才发） */
    if (sni && sni[0]) {
        u32 sl = 0; while (sni[sl]) sl++;
        if (sl > 255) sl = 255;
        out[n++] = 0x00; out[n++] = 0x00;
        out[n++] = (u8)((sl + 5) >> 8); out[n++] = (u8)(sl + 5);
        out[n++] = (u8)((sl + 3) >> 8); out[n++] = (u8)(sl + 3);
        out[n++] = 0x00;
        out[n++] = (u8)(sl >> 8); out[n++] = (u8)sl;
        for (u32 i = 0; i < sl; i++) out[n++] = (u8)sni[i];
    }
    /* supported_groups: x25519 */
    out[n++] = 0x00; out[n++] = 0x0a; out[n++] = 0x00; out[n++] = 0x04;
    out[n++] = 0x00; out[n++] = 0x02; out[n++] = 0x00; out[n++] = 0x1d;
    /* signature_algorithms */
    out[n++] = 0x00; out[n++] = 0x0d; out[n++] = 0x00; out[n++] = 0x08;
    out[n++] = 0x00; out[n++] = 0x06;
    out[n++] = 0x08; out[n++] = 0x04;   /* rsa_pss_rsae_sha256 */
    out[n++] = 0x08; out[n++] = 0x05;   /* rsa_pss_rsae_sha384 */
    out[n++] = 0x04; out[n++] = 0x01;   /* rsa_pkcs1_sha256 */
    /* supported_versions: TLS 1.3 */
    out[n++] = 0x00; out[n++] = 0x2b; out[n++] = 0x00; out[n++] = 0x03;
    out[n++] = 0x02; out[n++] = 0x03; out[n++] = 0x04;
    /* key_share: x25519 公钥 */
    out[n++] = 0x00; out[n++] = 0x33; out[n++] = 0x00; out[n++] = 0x26;
    out[n++] = 0x00; out[n++] = 0x24;
    out[n++] = 0x00; out[n++] = 0x1d; out[n++] = 0x00; out[n++] = 0x20;
    for (int i = 0; i < 32; i++) out[n++] = c->eph_pub[i];

    /* v1.51：PSK 恢复扩展。psk_key_exchange_modes（只会 psk_dhe_ke）+
     * pre_shared_key（identity=ticket，obfuscated_ticket_age=票龄^加数，
     * binder 先占位）。RFC 8446 §4.2.10：pre_shared_key 必须是最后一个扩展 */
    u32 binder_off = 0;
    if (psk && psk->ticket && psk->tlen) {
        u32 tl = psk->tlen;
        out[n++] = 0x00; out[n++] = 0x2d;        /* psk_key_exchange_modes */
        out[n++] = 0x00; out[n++] = 0x02;
        out[n++] = 0x01; out[n++] = 0x01;        /* 列表长 1，模式 psk_dhe_ke(1)。
                                                    RFC 8446 §4.2.9：psk_ke=0、psk_dhe_ke=1，
                                                    v1.51 曾把两值对调导致 openssl 静默回退 */
        out[n++] = 0x00; out[n++] = 0x29;        /* pre_shared_key */
        u32 extd = (tl + 8) + 2 + 1 + 32;        /* identities列表长字段+条目
                                                    +binders长字段+binder条目 */
        out[n++] = (u8)(extd >> 8); out[n++] = (u8)extd;
        out[n++] = (u8)((tl + 6) >> 8); out[n++] = (u8)(tl + 6);
        out[n++] = (u8)(tl >> 8); out[n++] = (u8)tl;
        for (u32 i = 0; i < tl; i++) out[n++] = psk->ticket[i];
        u32 age_ms = 0;                          /* 存入至今的毫秒数 */
#ifndef TLS13_HOST_TEST
        age_ms = (u32)((u64)(rtc_wall_secs() - psk->born) * 1000ULL);
#endif
        u32 obf = psk->age_add ^ age_ms;
        out[n++] = (u8)(obf >> 24); out[n++] = (u8)(obf >> 16);
        out[n++] = (u8)(obf >> 8);  out[n++] = (u8)obf;
        out[n++] = 0x00; out[n++] = 0x21;        /* binders 列表长 33 */
        out[n++] = 0x20;                         /* binder 条目长 32 */
        binder_off = n;
        for (int i = 0; i < 32; i++) out[n++] = 0;   /* binder 占位 */
    }

    u32 ext_len = n - ext_len_pos - 2;
    out[ext_len_pos] = (u8)(ext_len >> 8); out[ext_len_pos+1] = (u8)ext_len;
    u32 hs_len = n - hs_len_pos - 3;
    out[hs_len_pos] = (u8)(hs_len >> 16);
    out[hs_len_pos+1] = (u8)(hs_len >> 8);
    out[hs_len_pos+2] = (u8)hs_len;
    u32 rec_len = n - rec_len_pos - 2;
    out[rec_len_pos] = (u8)(rec_len >> 8); out[rec_len_pos+1] = (u8)rec_len;

    /* v1.51：binder = HMAC(finished_key, TH(截断 CH))。长度回填先行，
     * 再对 out[0..binder_off-3) 算哈希（含 4 字节握手头）。
     * binder_key = Derive-Secret(Extract(0, PSK), "res binder", "")——
     * 注意 Derive-Secret 的空消息上下文是 Hash("")（空转录哈希），
     * 不是零长上下文（RFC 8446 §7.1；RFC 8448 §4 向量实测命中）。
     * finished_key = ExpandLabel(binder_key, "finished", "")——这个才是
     * 真零长上下文（§4.4.4），所以完整握手一直没事 */
    if (binder_off) {
        u8 zeros[32], early[32], bk[32], fk[32], th[32], empty_hash[32];
        xzero(zeros, 32);
        hkdf_extract(zeros, 32, psk->psk, 32, early);
        sha256((const u8 *)"", 0, empty_hash);
        hkdf_expand_label(early, "res binder", empty_hash, 32, bk, 32);
        hkdf_expand_label(bk, "finished", (const u8 *)"", 0, fk, 32);
        sha256(out, binder_off - 3, th);         /* RFC 8446 §4.2.11.2：截断到
                                                    identities 字段为止（含），
                                                    binders 列表连同其长度字段
                                                    （00 21 20 共 3 字节）一并
                                                    剔除；但消息总长/扩展块长/
                                                    pre_shared_key 扩展长仍按
                                                    完整值回填后再哈希。必须含
                                                    4 字节握手头 out[0..4] */
        hmac_sha256(fk, 32, th, 32, out + binder_off);
    }
    (void)cap;
    return n;
}

/* --- 记录层加解密 --- */
static void make_aad(u8 aad[5], u8 type, u32 len) {
    aad[0] = type; aad[1] = 0x03; aad[2] = 0x03;
    aad[3] = (u8)(len >> 8); aad[4] = (u8)len;
}

static void seal_record(tls13_conn *c, u8 type, u8 itype, const u8 *plain,
                        u32 plen, u8 *out, u32 *outlen) {
    const u8 *key = c->phase ? c->client_ap_key : c->client_hs_key;
    const u8 *biv = c->phase ? c->client_ap_iv  : c->client_hs_iv;
    u8 iv12[12];
    for (int i = 0; i < 12; i++) iv12[i] = biv[i];
    u64 seq = c->client_seq++;
    for (int i = 0; i < 8; i++)
        iv12[4+i] ^= (u8)(seq >> (8*(7-i)));
    u8 aad[5];
    u32 clen = plen + 1;                     /* 明文 + inner type */
    u32 wire = clen + 16;                    /* 记录长度 = 密文 + inner + tag */
    make_aad(aad, type, wire);               /* AAD 与线上记录头一致 */
    u8 *ct = out + 5;
    for (u32 i = 0; i < plen; i++) ct[i] = plain[i];
    ct[plen] = itype;                        /* inner content type */
    chacha_xor(key, 1, iv12, ct, ct, clen);  /* inner type 一并加密 */
    aead_mac(out + 5 + clen, key, iv12, aad, 5, ct, clen);
    out[0] = type; out[1] = 0x03; out[2] = 0x03;
    out[3] = (u8)(wire >> 8); out[4] = (u8)wire;
    *outlen = 5 + clen + 16;
}

/* 解一条 0x17 记录（含 5 字节头），明文写到 out，返回明文长度，负数错 */
static int open_record(tls13_conn *c, const u8 *rec, u32 reclen,
                       u8 *out, u32 cap) {
    if (reclen < 5 + 17) return TLS13_E_AEAD;
    u32 clen = ((u32)rec[3] << 8) | rec[4];
    if (clen < 17 || 5 + clen > reclen) return TLS13_E_AEAD;
    u32 body = clen - 16;                    /* 密文体（不含 tag） */
    if (body - 1 > cap) return TLS13_E_INTERNAL;
    const u8 *key = c->phase ? c->server_ap_key : c->server_hs_key;
    u8 iv12[12];
    for (int i = 0; i < 12; i++) iv12[i] = (c->phase ? c->server_ap_iv : c->server_hs_iv)[i];
    u64 seq = c->server_seq++;
    for (int i = 0; i < 8; i++)
        iv12[4+i] ^= (u8)(seq >> (8*(7-i)));
    const u8 *ct = rec + 5;
    chacha_xor(key, 1, iv12, ct, out, body);
    u8 tag[16], want[16];
    aead_mac(tag, key, iv12, rec, 5, ct, body);
    for (int i = 0; i < 16; i++) want[i] = ct[body + i];
    for (int i = 0; i < 16; i++)
        if (tag[i] != want[i]) return TLS13_E_AEAD;
    /* 明文 = 内容 || 0 填充 || inner type：最后一个非零字节就是 inner type，
       不能先扔末字节再扫零——EE 等以 00 结尾的消息会被误剥 */
    int end = (int)body - 1;
    while (end > 0 && out[end] == 0) end--;
    if (out[end] == 0) return TLS13_E_AEAD;  /* 整段全零，异常 */
    return end;
}

/* ============ 6.5 v1.42：真握手（RFC 8446 客户端主线） ============ */

/* 传输抽象：宿主机走 POSIX TCP（对拍 OpenSSL s_server），
   内核走 tcp_send/tcp_recv。io_recv 返回：>0 字节，0=对端关，-1=超时/错
   v1.51：超时 600→3000 tick（30s）——chat 接口推理常超 6s，
   旧值把「服务器还在想」当成「对端没了」，表现为握手 OK 却 0 字节 */
#ifdef TLS13_HOST_TEST
static int io_sock = -1;
static int io_connect(u32 ip, u16 port) {
    (void)ip;                             /* 宿主机固定打本机 s_server */
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    struct timeval tv = { 10, 0 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    struct sockaddr_in a;
    for (int i = 0; i < (int)sizeof a; i++) ((u8 *)&a)[i] = 0;
    a.sin_family = AF_INET;
    a.sin_port = ((u16)port >> 8) | (u16)(port << 8);      /* 大端 */
    a.sin_addr.s_addr = 0x0100007f;                        /* 127.0.0.1 */
    if (connect(s, (struct sockaddr *)&a, sizeof a)) { close(s); return -1; }
    io_sock = s;
    return 0;
}
static int io_send(const u8 *p, u32 n) {
    u32 off = 0;
    while (off < n) {
        int r = (int)send(io_sock, p + off, n - off, 0);
        if (r <= 0) return -1;
        off += (u32)r;
    }
    return 0;
}
static int io_recv(u8 *out, u32 max) {
    return (int)recv(io_sock, out, max, 0);
}
static void io_close(void) {
    if (io_sock >= 0) close(io_sock);
    io_sock = -1;
}
#else
static int io_connect(u32 ip, u16 port) { return tcp_connect(ip, port); }
static int io_send(const u8 *p, u32 n)  { return tcp_send(p, n); }
static int io_recv(u8 *out, u32 max)    { return tcp_recv(out, max, 3000); }
static void io_close(void)              { tcp_close(); }
#endif

static void xcopy(u8 *d, const u8 *s, u32 n) { while (n--) *d++ = *s++; }
static void xzero(u8 *d, u32 n) { while (n--) *d++ = 0; }

/* 收满 n 字节才算数（TCP 是字节流，一条记录可能分好几段到） */
static int recv_exact(u8 *dst, u32 n) {
    u32 off = 0;
    while (off < n) {
        int r = io_recv(dst + off, n - off);
        if (r <= 0) return -1;
        off += (u32)r;
    }
    return 0;
}

static tls13_conn hc;                        /* 单连接现场 */

/* ---- v1.51：会话恢复缓存（NST/ticket） ----
 * 服务器握手后发 NewSessionTicket：存下 ticket + 由它派生的 PSK，
 * 下次连同一台服务器直接 PSK 恢复（psk_dhe_ke）——省掉证书链验证
 * 和整轮 ECDHE 证书验签，握手更短。内核构建专用（要墙钟算票龄）。 */
#ifndef TLS13_HOST_TEST
#define SESS_MAX 4
#define SESS_TICKET_CAP 512
typedef struct {
    u8  used;
    u32 tlen;
    u8  ticket[SESS_TICKET_CAP];
    u8  psk[32];
    u32 age_add;             /* 服务器给的票龄混淆加数 */
    u32 lifetime;            /* 票据有效期（秒） */
    u64 born;                /* 存入时的墙钟（算票龄用） */
    u16 port;
    char host[64];
} sess_ent;
static sess_ent sess_cache[SESS_MAX];        /* BSS 约 2.5KB */
static int sess_next;

static int sess_host_eq(const char *a, const char *b) {
    u32 i = 0;
    for (; a[i] && b[i]; i++)
        if ((a[i] | 0x20) != (b[i] | 0x20)) return 0;
    return a[i] == 0 && b[i] == 0;
}

static sess_ent *sess_lookup(const char *host, u16 port) {
    if (!host || !host[0]) return 0;
    for (int i = 0; i < SESS_MAX; i++) {
        sess_ent *e = &sess_cache[i];
        if (!e->used || e->port != port || !sess_host_eq(e->host, host))
            continue;
        if ((u64)(rtc_wall_secs() - e->born) < e->lifetime) {
            printf("tls13: ticket found for %s\n", host);
            return e;
        }
    }
    return 0;
}

static void sess_store(const char *host, u16 port,
                       const u8 *ticket, u32 tlen, const u8 *psk,
                       u32 age_add, u32 lifetime) {
    if (!host || !host[0] || !ticket || tlen == 0 || tlen > SESS_TICKET_CAP)
        return;
    sess_ent *e = &sess_cache[sess_next];
    sess_next = (sess_next + 1) % SESS_MAX;
    xzero((u8 *)e, sizeof *e);
    e->used = 1;
    e->tlen = tlen;
    e->age_add = age_add;
    e->lifetime = lifetime ? lifetime : 86400;
    e->born = rtc_wall_secs();
    e->port = port;
    xcopy(e->ticket, ticket, tlen);
    xcopy(e->psk, psk, 32);
    u32 i = 0;
    while (host[i] && i < sizeof e->host - 1) { e->host[i] = host[i]; i++; }
    e->host[i] = 0;
}

/* 应用期收到 NewSessionTicket：PSK = HKDF-Expand-Label(RMS,
 * "resumption", ticket_nonce, 32)，连 ticket 一起入缓存 */
static void sess_take_nst(const tls13_conn *c, const char *host, u16 port,
                          const u8 *b, u32 mlen) {
    if (!c->have_rms) return;
    if (mlen < 4 + 4 + 1 + 1 + 2) return;
    u32 lifetime = ((u32)b[0] << 24) | ((u32)b[1] << 16)
                 | ((u32)b[2] << 8)  | b[3];
    u32 age_add  = ((u32)b[4] << 24) | ((u32)b[5] << 16)
                 | ((u32)b[6] << 8)  | b[7];
    u32 nl = b[8];
    if (9 + nl + 2 > mlen) return;
    u32 tl = ((u32)b[9 + nl] << 8) | b[9 + nl + 1];
    if (9 + nl + 2 + tl > mlen || tl == 0 || tl > SESS_TICKET_CAP) return;
    u8 psk[32];
    hkdf_expand_label(c->res_master, "resumption", b + 9, nl, psk, 32);
    sess_store(host, port, b + 9 + nl + 2, tl, psk, age_add, lifetime);
    printf("tls13: ticket stored (%dB, nonce %dB)\n", tl, nl);
}
#endif /* !TLS13_HOST_TEST */

/* v1.48 根因修复：REC_CAP 16400 → 16645。RFC 8446 §5.1 允许对端发
   2^14+256 字节的 TLSCiphertext（httpbin.org 实测就发 16401 字节的
   记录），旧值连 16406 都装不下，rlen+5 超限直接 break，got=0——
   「握手成功却 0 字节」。按 RFC 上限给足：5 头 + 16384 + 256。 */
#define REC_CAP (16384 + 256 + 5)
static u8 rec_buf[REC_CAP];                  /* 收到的原始记录（含头） */
static u8 dec_buf[REC_CAP];                  /* 解密后的记录明文 */
static u8 hs_buf[16384];                     /* 握手消息攒缓冲 */
static u32 hs_len;

/* 服务器 Finished 校验 + 客户端 Finished + 切应用钥匙 */
static int hs_finish_server(tls13_conn *c, const u8 *msg, u32 mlen) {
    if (mlen != 4 + 32) return TLS13_E_PARSE;
    if (!c->s_hs_sec[0] && !c->s_hs_sec[1]) return TLS13_E_INTERNAL;

    /* 1. 服务器 Finished 校验：HMAC(sfin_key, TH(CH..CV))，先于入 transcript */
    u8 th_cv[32];
    transcript_hash(c, th_cv);
    u8 sfin_key[32], want[32];
    hkdf_expand_label(c->s_hs_sec, "finished", (const u8 *)"", 0, sfin_key, 32);
    hmac_sha256(sfin_key, 32, th_cv, 32, want);
    for (int i = 0; i < 32; i++)
        if (msg[4 + i] != want[i]) return TLS13_E_FINISHED;

    /* 2. 服务器 Finished 入 transcript → master → 双向应用钥匙 */
    transcript_update(c, msg, mlen);
    u8 th_all[32];
    transcript_hash(c, th_all);
    u8 derived1[32], master[32], c_ap_sec[32], s_ap_sec[32];
    {   /* RFC 8446 §7.1：master 的 salt 是 Derive-Secret(hs, "derived", Hash(""))
           —— 上下文是空哈希，不是 transcript 哈希（v1.42 根因③） */
        u8 empty_hash[32], zeros[32];
        sha256((const u8 *)"", 0, empty_hash);
        derive_secret(c->hs_secret, "derived", empty_hash, derived1);
        xzero(zeros, 32);
        hkdf_extract(derived1, 32, zeros, 32, master);
    }
    derive_secret(master, "c ap traffic", th_all, c_ap_sec);
    derive_secret(master, "s ap traffic", th_all, s_ap_sec);
    aead_keyiv(c_ap_sec, c->client_ap_key, c->client_ap_iv);
    aead_keyiv(s_ap_sec, c->server_ap_key, c->server_ap_iv);
#ifdef TLS13_DBG
    fprintf(stderr, "DBG th_all:");
    for (int i = 0; i < 32; i++) fprintf(stderr, " %02x", th_all[i]);
    fprintf(stderr, "\nDBG master:");
    for (int i = 0; i < 32; i++) fprintf(stderr, " %02x", master[i]);
    fprintf(stderr, "\nDBG client_ap_key:");
    for (int i = 0; i < 32; i++) fprintf(stderr, " %02x", c->client_ap_key[i]);
    fprintf(stderr, "\nDBG client_ap_iv:");
    for (int i = 0; i < 12; i++) fprintf(stderr, " %02x", c->client_ap_iv[i]);
    fprintf(stderr, "\n");
#endif

    /* 3. 客户端 Finished（HMAC(cfin_key, TH(CH..SF))，握手钥匙封） */
    u8 cfin_key[32], vf[32];
    hkdf_expand_label(c->c_hs_sec, "finished", (const u8 *)"", 0, cfin_key, 32);
    hmac_sha256(cfin_key, 32, th_all, 32, vf);
    u8 cf[36], sealed[96];
    u32 sealed_len;
    cf[0] = 20; cf[1] = 0; cf[2] = 0; cf[3] = 32;
    xcopy(cf + 4, vf, 32);
    /* RFC 8446 §5：钥匙建立后的握手消息也套 application_data 外皮（0x17），
       inner type 才是 handshake（0x16） */
    seal_record(c, 0x17, 0x16, cf, sizeof cf, sealed, &sealed_len);
#ifdef TLS13_DBG
    fprintf(stderr, "DBG client finished sealed %u bytes:", sealed_len);
    for (u32 i = 0; i < sealed_len; i++) fprintf(stderr, " %02x", sealed[i]);
    fprintf(stderr, "\nDBG c_hs_sec:");
    for (int i = 0; i < 32; i++) fprintf(stderr, " %02x", c->c_hs_sec[i]);
    fprintf(stderr, "\nDBG client_hs_key:");
    for (int i = 0; i < 32; i++) fprintf(stderr, " %02x", c->client_hs_key[i]);
    fprintf(stderr, "\nDBG client_hs_iv:");
    for (int i = 0; i < 12; i++) fprintf(stderr, " %02x", c->client_hs_iv[i]);
    fprintf(stderr, "\n");
#endif
    if (io_send(sealed, sealed_len)) return TLS13_E_TCP;

    /* v1.51：客户端 Finished 入 transcript → resumption master secret。
     * RMS = Derive-Secret(master, "res master", TH(CH..CF))——服务器等
     * NST 发来后，两边用同一把 RMS+nonce 派生 PSK 供下次恢复 */
    transcript_update(c, cf, sizeof cf);
    {
        u8 th_cf[32];
        transcript_hash(c, th_cf);
        derive_secret(master, "res master", th_cf, c->res_master);
        c->have_rms = 1;
    }

    /* 4. 切应用钥匙，序号归零 */
    c->phase = 1;
    c->client_seq = 0;
    c->server_seq = 0;
    c->state = ST_CONNECTED;
    return TLS13_OK;
}

/* ServerHello：解析 key_share、算 ECDHE、装双向握手钥匙 */
static int hs_server_hello(tls13_conn *c, const u8 *msg, u32 mlen) {
    if (c->state != ST_WAIT_SH) return TLS13_E_PARSE;
    if (mlen < 2 + 32 + 1 + 2 + 1 + 2) return TLS13_E_PARSE;
    const u8 *b = msg + 4;
    u32 o = 2 + 32;                          /* legacy ver + random */
    u32 sidlen = b[o]; o += 1 + sidlen;
    if (o + 4 > mlen) return TLS13_E_PARSE;
    u32 suite = ((u32)b[o] << 8) | b[o + 1];
    o += 2 + 1;                              /* 套件 + compression */
    if (o + 2 > mlen) return TLS13_E_PARSE;
    u32 exts = ((u32)b[o] << 8) | b[o + 1];
    o += 2;
    if (o + exts != mlen - 4) return TLS13_E_PARSE;   /* o 是体内偏移，mlen 含 4 字节头 */

    u32 e = o;
    int found_ks = 0, ver13 = 0;
    u8 srv_pub[32];
    while (e + 4 <= o + exts) {
        u32 et = ((u32)b[e] << 8) | b[e + 1];
        u32 el = ((u32)b[e + 2] << 8) | b[e + 3];
        if (e + 4 + el > o + exts) return TLS13_E_PARSE;
        if (et == 0x0033 && el >= 36) {      /* key_share：SH 里是 grp(2)+len(2)+key(32) */
            u32 grp = ((u32)b[e + 4] << 8) | b[e + 5];
            u32 kl = ((u32)b[e + 6] << 8) | b[e + 7];
            if (grp == 0x001d && kl == 32) {
                xcopy(srv_pub, b + e + 8, 32);
                found_ks = 1;
            }
        } else if (et == 0x002b && el == 2) { /* supported_versions */
            ver13 = (b[e + 4] == 0x03 && b[e + 5] == 0x04);
        } else if (et == 0x0029 && el == 2) { /* v1.51：pre_shared_key */
            /* 服务器点了我们提供的身份（selected_identity==0）= 接受恢复。
             * 没点就是它不认这张票，走全量握手，PSK 静默作废 */
            u32 sel = ((u32)b[e + 4] << 8) | b[e + 5];
            if (sel == 0) c->resumed = 1;
        }
        e += 4 + el;
    }
    if (e != o + exts)   return TLS13_E_PARSE;
    if (suite != 0x1303) return TLS13_E_PARSE;   /* 只会算 ChaCha20 */
    if (!found_ks || !ver13) return TLS13_E_PARSE;

    /* ECDHE → 握手钥匙日程。恢复时 early = Extract(0, PSK)（RFC 8446
     * §7.1），全量时 early = Extract(0, 0)——SH 里有没有 PSK 扩展决定走哪条 */
    u8 shared[32], zeros[32], empty_hash[32], early[32], derived0[32];
    x25519(shared, c->eph_priv, srv_pub);
    int allz = 1;
    for (int i = 0; i < 32; i++) if (shared[i]) { allz = 0; break; }
    if (allz) return TLS13_E_PARSE;
    xzero(zeros, 32);
    sha256((const u8 *)"", 0, empty_hash);
    if (c->resumed) hkdf_extract(zeros, 32, c->psk, 32, early);
    else            hkdf_extract(zeros, 32, zeros, 32, early);
    derive_secret(early, "derived", empty_hash, derived0);

    transcript_update(c, msg, mlen);         /* SH 入 transcript */
    u8 th_chsh[32];
    transcript_hash(c, th_chsh);
    hkdf_extract(derived0, 32, shared, 32, c->hs_secret);
    derive_secret(c->hs_secret, "c hs traffic", th_chsh, c->c_hs_sec);
    derive_secret(c->hs_secret, "s hs traffic", th_chsh, c->s_hs_sec);
    aead_keyiv(c->c_hs_sec, c->client_hs_key, c->client_hs_iv);
    aead_keyiv(c->s_hs_sec, c->server_hs_key, c->server_hs_iv);
    c->client_seq = 0;
    c->server_seq = 0;
    c->state = ST_WAIT_EE;
    return TLS13_OK;
}

/* v1.46：host 只含数字/点/冒号算 IP 字面量——IP 直连跳过 SAN 主机名核对 */
static int host_is_ip_literal(const char *h) {
    if (!h || !h[0]) return 1;
    for (u32 i = 0; h[i]; i++) {
        char ch = h[i];
        if (!((ch >= '0' && ch <= '9') || ch == '.' || ch == ':')) return 0;
    }
    return 1;
}

/* 客户端完整握手 + 加密收发一轮请求/响应
 * ip/port：对端；sni：域名（可空）；req：握手成功后加密发出的请求
 * resp/resp_cap/resp_len：解密后的响应（对端关或收满为止）
 * 返回 TLS13_OK 或负错误码 */
int tls13_client(u32 ip, u16 port, const char *sni,
                 const char *req, u32 reqlen,
                 u8 *resp, u32 resp_cap, u32 *resp_len) {
    tls13_conn *c = &hc;
    xzero((u8 *)c, sizeof *c);
    sha256_inc_init(&c->tr);    /* xzero 清掉的是全零，不是 SHA-256 IV */
    hs_len = 0;
    *resp_len = 0;
    u8 *cert_msg = 0; u32 cert_len = 0;     /* v1.44：证书消息体捕获 */

    /* -- ClientHello -- */
    tls13_rand32(c->eph_priv);
    static u8 ch[1024], sealed[2048];    /* 内核栈仅 4KB，大缓冲必须 static；
                                            sealed 只装外发记录（CH/Finished/GET/close_notify）；
                                            ch v1.51 扩到 1024 装 PSK ticket */
    const tls13_psk *use_psk = 0;
#ifndef TLS13_HOST_TEST
    tls13_psk pk;
    sess_ent *sess = sess_lookup(sni, port);
    if (sess) {
        xzero((u8 *)&pk, sizeof pk);
        pk.ticket = sess->ticket; pk.tlen = sess->tlen;
        pk.age_add = sess->age_add; pk.born = sess->born;
        pk.psk = sess->psk;
        use_psk = &pk;
        xcopy(c->psk, sess->psk, 32);    /* SH 点名恢复时算钥匙日程用 */
    }
#endif
    u32 chlen = build_client_hello(c, ch, sizeof ch, sni, use_psk);
    transcript_update(c, ch + 5, chlen - 5);
#ifdef TLS13_DBG
    fprintf(stderr, "DBG chlen=%u connecting\n", chlen);
#endif
    if (io_connect(ip, port)) return TLS13_E_TCP;
#ifdef TLS13_DBG
    fprintf(stderr, "DBG connected, sending\n");
#endif
    if (io_send(ch, chlen)) { io_close(); return TLS13_E_TCP; }
#ifdef TLS13_DBG
    fprintf(stderr, "DBG sent, waiting SH\n");
#endif
    c->state = ST_WAIT_SH;

    /* -- 记录循环：SH → EE → Cert → CV → Finished -- */
    int connected = 0;
    while (!connected) {
        if (recv_exact(rec_buf, 5)) { io_close(); return TLS13_E_TCP; }
        u32 rtype = rec_buf[0];
        u32 rlen = ((u32)rec_buf[3] << 8) | rec_buf[4];
        if (rlen + 5 > REC_CAP) { io_close(); return TLS13_E_PARSE; }
        if (recv_exact(rec_buf + 5, rlen)) { io_close(); return TLS13_E_TCP; }

        const u8 *plain;
        u32 plen;
#ifdef TLS13_DBG
        fprintf(stderr, "DBG rec type=%02x len=%u:", rtype, rlen);
        for (u32 i = 0; i < rlen + 5 && i < 40; i++)
            fprintf(stderr, " %02x", rec_buf[i]);
        fprintf(stderr, "\n");
#endif
        if (rtype == 0x14) continue;         /* CCS 兼容记录（middlebox workaround），跳过 */
        if (rtype == 0x15) {                 /* alert：握手期收到即失败 */
            io_close();
            return (rlen >= 2 && rec_buf[5] == 10)
                   ? TLS13_E_PARSE           /* unexpected_message 之外按解析错 */
                   : TLS13_E_PARSE;
        }
        if (rtype == 0x16) {
            plain = rec_buf + 5;
            plen = rlen;
        } else if (rtype == 0x17) {
            int m = open_record(c, rec_buf, rlen + 5,
                                dec_buf, sizeof dec_buf);
            if (m < 0) { io_close(); return m; }
            plain = dec_buf;
            plen = (u32)m;
        } else { io_close(); return TLS13_E_PARSE; }

        if (hs_len + plen > sizeof hs_buf) { io_close(); return TLS13_E_PARSE; }
        xcopy(hs_buf + hs_len, plain, plen);
        hs_len += plen;

        /* 攒够一条处理一条 */
        while (hs_len >= 4) {
            u32 mt = hs_buf[0];
            u32 ml = ((u32)hs_buf[1] << 16) | ((u32)hs_buf[2] << 8) | hs_buf[3];
            if (4 + ml > hs_len) break;
            int rc = 0;
#ifdef TLS13_DBG
            fprintf(stderr, "DBG hs msg mt=%u ml=%u hs_len=%u\n", mt, ml, hs_len);
#endif
            if (mt == 2)       rc = hs_server_hello(c, hs_buf, 4 + ml);
            else if (mt == 20) rc = hs_finish_server(c, hs_buf, 4 + ml);
            else if (mt == 8 || mt == 11 || mt == 15) {
                transcript_update(c, hs_buf, 4 + ml);   /* EE/Cert/CV 照抄 */
                if (mt == 11 && !cert_msg) {            /* v1.44：捕获证书消息体 */
                    cert_msg = (u8 *)tls13_malloc(ml);
                    if (cert_msg) { xcopy(cert_msg, hs_buf + 4, ml); cert_len = ml; }
                }
            }
            else if (mt == 4)  { /* NST 握手期不该来，忽略 */ }
            else rc = TLS13_E_PARSE;
            if (rc) { io_close(); return rc; }
            if (mt == 20) { connected = 1; break; }
            u32 used = 4 + ml;
            xcopy(hs_buf, hs_buf + used, hs_len - used);
            hs_len -= used;
        }
    }

    /* -- v1.44：证书验签（信任锚 + 有效期 + RSA PKCS#1 v1.5） --
     * 宿主机对拍跳过：s_server 自签证书不匹配沙箱 SWG 信任锚。 */
#ifdef TLS13_HOST_TEST
    if (cert_msg) { tls13_free(cert_msg); cert_msg = 0; }
    (void)cert_len;
#else
    if (!cert_msg && !c->resumed) { io_close(); return TLS13_E_CERT; }
    /* v1.51：PSK 恢复时服务器不发证书——身份由上次全量握手 + binder 保证 */
    {
        int vr = x509_verify_leaf_host(cert_msg, cert_len, rtc_wall_secs(),
                                       host_is_ip_literal(sni) ? 0 : sni);
        if (cert_msg) { tls13_free(cert_msg); cert_msg = 0; }
        if (vr) { io_close(); return vr == X509_E_HOST ? TLS13_E_HOST
                                                       : TLS13_E_CERT; }
    }
#endif

    /* v1.51：恢复成功打一行——服务器在 SH 里点名了我们的票并验过 binder */
#ifndef TLS13_HOST_TEST
    if (c->resumed)
        printf("tls13: session resumed (%s)\n", sni ? sni : "");
#endif

    /* -- 应用数据：加密发请求，解密收响应（NST 跳过） -- */
    if (req && reqlen) {
        u32 slen;
        seal_record(c, 0x17, 0x17, (const u8 *)req, reqlen, sealed, &slen);
        if (io_send(sealed, slen)) { io_close(); return TLS13_E_TCP; }
    }
    u32 got = 0, body_got = 0, hdr_end = 0, cl = 0;
    int has_cl = 0;
    int sink_on = (stream_sink != 0);    /* v1.50：流式落盘开关 */
    for (;;) {
        int done = 0;
        if (recv_exact(rec_buf, 5)) break;   /* 对端关或超时 = 收尾 */
        u32 rtype = rec_buf[0];
        u32 rlen = ((u32)rec_buf[3] << 8) | rec_buf[4];
        if (rlen + 5 > REC_CAP) break;
        if (recv_exact(rec_buf + 5, rlen)) break;
        if (rtype == 0x14) continue;         /* CCS 兼容记录，跳过 */
#ifndef TLS13_HOST_TEST
        if (rtype == 0x16) {                 /* v1.51：应用期的 NST（外层握手皮，
                                                内层用应用钥匙加密） */
            int mn = open_record(c, rec_buf, rlen + 5, dec_buf, sizeof dec_buf);
            if (mn < 0) break;
            printf("tls13: app-phase hs record (%d bytes)\n", mn);
            u32 o2 = 0;
            while (o2 + 4 <= (u32)mn) {
                u32 mt2 = dec_buf[o2];
                u32 ml2 = ((u32)dec_buf[o2+1] << 16) | ((u32)dec_buf[o2+2] << 8)
                        | dec_buf[o2+3];
                if (o2 + 4 + ml2 > (u32)mn) break;
                if (mt2 == 4)                /* NewSessionTicket → 派生 PSK 入缓存 */
                    sess_take_nst(c, sni, port, dec_buf + o2 + 4, ml2);
                o2 += 4 + ml2;
            }
            continue;
        }
#endif
        if (rtype != 0x17) break;            /* alert/close_notify */
        int m = open_record(c, rec_buf, rlen + 5, dec_buf, sizeof dec_buf);
#ifdef TLS13_DBG
        fprintf(stderr, "DBG app rec len=%u open=%d\n", rlen, m);
        fprintf(stderr, "DBG app rec:");
        for (u32 i = 0; i < rlen + 5; i++) fprintf(stderr, " %02x", rec_buf[i]);
        fprintf(stderr, "\nDBG server_ap_key:");
        for (int i = 0; i < 32; i++) fprintf(stderr, " %02x", c->server_ap_key[i]);
        fprintf(stderr, "\nDBG server_ap_iv:");
        for (int i = 0; i < 12; i++) fprintf(stderr, " %02x", c->server_ap_iv[i]);
        fprintf(stderr, "\n");
#endif
        if (m < 0) break;
        /* close_notify：明文 2 字节 [级别, 0]，先于 NST 跳过判断 */
        if (m == 2 && dec_buf[1] == 0 && dec_buf[0] <= 2) break;
        u32 off = 0;
        while (off + 4 <= (u32)m) {          /* 应用期的 NST 整条跳过 */
            u32 mt = dec_buf[off];
            u32 ml = ((u32)dec_buf[off+1] << 16) | ((u32)dec_buf[off+2] << 8)
                   | dec_buf[off+3];
            if (mt <= 24 && off + 4 + ml <= (u32)m) {
#ifndef TLS13_HOST_TEST
                if (mt == 4)             /* v1.51：NewSessionTicket（0x17 外皮，
                                            Cloudflare 中间盒兼容模式）→ 派生 PSK 入缓存 */
                    sess_take_nst(c, sni, port, dec_buf + off + 4, ml);
#endif
                off += 4 + ml; continue;
            }
            break;
        }
        if (off < (u32)m) {
            u32 take = (u32)m - off;
            u32 cpy = take;
            if (cpy > resp_cap - got) cpy = resp_cap - got;
            xcopy(resp + got, dec_buf + off, cpy);
            got += cpy;
            /* 头部边界 + Content-Length 只解析一次（v1.50 挪出循环） */
            if (!hdr_end && got > 4) {
                for (u32 i = 0; i + 3 < got; i++)
                    if (resp[i] == 13 && resp[i+1] == 10 &&
                        resp[i+2] == 13 && resp[i+3] == 10) { hdr_end = i + 4; break; }
                if (hdr_end) {
                    for (u32 i = 0; i + 15 < hdr_end; i++) {
                        if ((resp[i] | 0x20) == 'c' && resp[i+1] == 'o' &&
                            resp[i+2] == 'n' && resp[i+3] == 't' &&
                            resp[i+4] == 'e' && resp[i+5] == 'n' &&
                            resp[i+6] == 't' && resp[i+7] == '-' &&
                            resp[i+8] == 'l' && (resp[i+9] | 0x20) == 'e' &&
                            resp[i+10] == 'n' && resp[i+11] == 'g' &&
                            resp[i+12] == 't' && resp[i+13] == 'h' &&
                            resp[i+14] == ':' ) {
                            u32 j = i + 15;
                            while (j < hdr_end && (resp[j] == ' ' || resp[j] == '\t')) j++;
                            while (j < hdr_end && resp[j] >= '0' && resp[j] <= '9') {
                                cl = cl * 10 + (resp[j] - '0'); j++;
                            }
                            has_cl = 1; break;
                        }
                    }
                }
            }
            if (hdr_end && sink_on) {
                /* v1.50：正文边收边交给 sink，缓冲只留头部——
                 * 64KB 的坑位装得下任意长的正文 */
                u32 nb = got - hdr_end;
                if (nb) {
                    if (stream_sink(stream_sink_ctx, resp + hdr_end, nb)) {
                        io_close(); return TLS13_E_SINK;
                    }
                    body_got += nb;
                    got = hdr_end;
                }
                u32 ov = take - cpy;         /* 缓冲装不下的部分直送 sink */
                if (ov) {
                    if (stream_sink(stream_sink_ctx, dec_buf + off + cpy, ov)) {
                        io_close(); return TLS13_E_SINK;
                    }
                    body_got += ov;
                }
            } else if (got == resp_cap) {
                done = 1;                    /* 老行为：缓冲满即停 */
            }
            /* HTTP 最小完整性：有 Content-Length 且正文收齐即完 */
            if (!done && has_cl) {
                u32 body_total = sink_on ? body_got
                                         : (hdr_end && got > hdr_end ? got - hdr_end : 0);
                if (body_total >= cl) done = 1;
            }
        }
        if (done) break;
    }
    /* 礼貌关闭：发自己的 close_notify（失败不追究） */
    {
        u8 alert[2] = {1, 0}, slen2;
        u32 sl;
        seal_record(c, 0x17, 0x16, alert, 2, sealed, &sl);
        io_send(sealed, sl);
        (void)slen2;
    }
    *resp_len = got;
    io_close();
    return TLS13_OK;
}

/* ---- v1.43：HTTPS 一体化封装（仅内核构建） ----
 * DNS → TLS 1.3 握手 → 加密收发 → 解析状态行，一步到位。
 * shell 的 https 命令和 501 号系统调用都走这里。
 * 返回 TLS13_OK 时 *status 是 HTTP 状态码（解析不出为 0）。 */
#ifndef TLS13_HOST_TEST
int tls13_http(const char *host, u16 port,
               const char *req, u32 reqlen,
               u8 *resp, u32 resp_cap, u32 *resp_len, int *status) {
    u32 ip;
    if (net_parse_ip(host, &ip) != 0) {
        if (net_dns(host) != 0) return TLS13_E_DNS;
        ip = net_dns_ip();
    }
    int rc = tls13_client(ip, port, host, req, reqlen,
                          resp, resp_cap, resp_len);
    if (rc != TLS13_OK) return rc;
    *status = 0;
    /* 状态行形如 "HTTP/1.0 200 OK"：跳过 "HTTP/1.x " 取三位数字 */
    if (*resp_len >= 12 && resp[0] == 'H' && resp[1] == 'T' &&
        resp[2] == 'T' && resp[3] == 'P' && resp[4] == '/' &&
        resp[5] == '1' && resp[6] == '.') {
        u32 i = 7;
        while (i < *resp_len && resp[i] != ' ') i++;
        if (i + 3 < *resp_len &&
            resp[i+1] >= '0' && resp[i+1] <= '9' &&
            resp[i+2] >= '0' && resp[i+2] <= '9' &&
            resp[i+3] >= '0' && resp[i+3] <= '9')
            *status = (resp[i+1]-'0') * 100 + (resp[i+2]-'0') * 10
                    + (resp[i+3]-'0');
    }
    return TLS13_OK;
}
#endif

/* ============ 7. 自测（RFC 已知答案） ============ */

static int hex_eq(const u8 *got, u32 gotlen, const char *want) {
    u32 n = 0;
    while (want[n*2] && want[n*2+1] && n < gotlen) {
        u8 hi = want[n*2], lo = want[n*2+1];
        u8 b = (u8)((hi > '9' ? hi-'a'+10 : hi-'0') * 16 +
                    (lo > '9' ? lo-'a'+10 : lo-'0'));
        if (got[n] != b) return 0;
        n++;
    }
    return want[n*2] == 0 && n == gotlen;
}

#ifdef TLS13_HOST_TEST
static void hexdump(const char *tag, const u8 *p, u32 n) {
    printf("%s: ", tag);
    for (u32 i = 0; i < n; i++) printf("%x%x", p[i] >> 4, p[i] & 15);
    printf("\n");
}
#define VCHECK(name, got, glen, want) do { \
    if (!hex_eq(got, glen, want)) { fails++; printf("FAIL %s\n", name); \
        if (glen <= 64) hexdump("  got", got, glen); printf("  want %s\n", want); } \
    else printf("ok   %s\n", name); } while (0)
#else
#define VCHECK(name, got, glen, want) do { \
    if (!hex_eq(got, glen, want)) fails++; } while (0)
#endif

int tls13_selftest(void) {
    int fails = 0;
    u8 buf[64], tag[16];

    /* --- HKDF RFC 5869 A.1 --- */
    {
        u8 ikm[22], salt[13], info[10], prk[32], okm[42];
        for (int i = 0; i < 22; i++) ikm[i] = 0x0b;
        for (int i = 0; i < 13; i++) salt[i] = (u8)i;
        for (int i = 0; i < 10; i++) info[i] = (u8)(0xf0 + i);
        hkdf_extract(salt, 13, ikm, 22, prk);
        VCHECK("hkdf-extract A.1", prk, 32,
               "077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5");
        hkdf_expand(prk, info, 10, okm, 42);
        VCHECK("hkdf-expand A.1", okm, 42,
               "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865");
    }

    /* --- X25519 RFC 7748 §5.2 --- */
    {
        static const u8 scalar[32] = {
            0xa5,0x46,0xe3,0x6b,0xf0,0x52,0x7c,0x9d,0x3b,0x16,0x15,0x4b,0x82,0x46,0x5e,0xdd,
            0x62,0x14,0x4c,0x0a,0xc1,0xfc,0x5a,0x18,0x50,0x6a,0x22,0x44,0xba,0x44,0x9a,0xc4 };
        static const u8 in[32] = {
            0xe6,0xdb,0x68,0x67,0x58,0x30,0x30,0xdb,0x35,0x94,0xc1,0xa4,0x24,0xb1,0x5f,0x7c,
            0x72,0x66,0x24,0xec,0x26,0xb3,0x35,0x3b,0x10,0xa9,0x03,0xa6,0xd0,0xab,0x1c,0x4c };
        u8 out[32];
        x25519(out, scalar, in);
        VCHECK("x25519 rfc7748 5.2", out, 32,
               "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552");
        /* §5.2 向量 2 */
        static const u8 sc2[32] = {
            0x4b,0x66,0xe9,0xd4,0xd1,0xb4,0x67,0x3c,0x5a,0xd2,0x26,0x91,0x95,0x7d,0x6a,0xf5,
            0xc1,0x1b,0x64,0x21,0xe0,0xea,0x01,0xd4,0x2c,0xa4,0x16,0x9e,0x79,0x18,0xba,0x0d };
        static const u8 in2[32] = {
            0xe5,0x21,0x0f,0x12,0x78,0x68,0x11,0xd3,0xf4,0xb7,0x95,0x9d,0x05,0x38,0xae,0x2c,
            0x31,0xdb,0xe7,0x10,0x6f,0xc0,0x3c,0x3e,0xfc,0x4c,0xd5,0x49,0xc7,0x15,0xa4,0x93 };
        x25519(out, sc2, in2);
        VCHECK("x25519 rfc7748 5.2 v2", out, 32,
               "95cbde9476e8907d7aade45cb4b873f88b595a68799fa152e6f8f7647aac7957");
        /* X25519(9,9) */
        {
            static const u8 nine[32] = { 9 };
            u8 s9[32];
            x25519(s9, nine, nine);
            VCHECK("x25519 9*9", s9, 32,
                   "422c8e7a6227d7bca1350b3e2bb7279f7897b87bb6854b783c60e80311ae3079");
        }
    }
    /* --- X25519 RFC 7748 §6.1 基点公钥 + 双方共享秘密 --- */
    {
        static const u8 a_priv[32] = {
            0x77,0x07,0x6d,0x0a,0x73,0x18,0xa5,0x7d,0x3c,0x16,0xc1,0x72,0x51,0xb2,0x66,0x45,
            0xdf,0x4c,0x2f,0x87,0xeb,0xc0,0x99,0x2a,0xb1,0x77,0xfb,0xa5,0x1d,0xb9,0x2c,0x2a };
        static const u8 b_priv[32] = {
            0x5d,0xab,0x08,0x7e,0x62,0x4a,0x8a,0x4b,0x79,0xe1,0x7f,0x8b,0x83,0x80,0x0e,0xe6,
            0x6f,0x3b,0xb1,0x29,0x26,0x18,0xb6,0xfd,0x1c,0x2f,0x8b,0x27,0xff,0x88,0xe0,0xeb };
        u8 a_pub[32], b_pub[32], s1[32], s2[32];
        x25519(a_pub, a_priv, X25519_BASE);
        x25519(b_pub, b_priv, X25519_BASE);
        VCHECK("x25519 base pub A", a_pub, 32,
               "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a");
        VCHECK("x25519 base pub B", b_pub, 32,
               "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f");
        x25519(s1, a_priv, b_pub);
        x25519(s2, b_priv, a_pub);
        VCHECK("x25519 shared 6.1", s1, 32,
               "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742");
        int same = 1;
        for (int i = 0; i < 32; i++) if (s1[i] != s2[i]) { same = 0; break; }
        if (!same) fails++;
    }

    /* --- ChaCha20 RFC 8439 §2.3.2 块函数 --- */
    {
        static const u8 key[32] = {
            0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f,
            0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x18,0x19,0x1a,0x1b,0x1c,0x1d,0x1e,0x1f };
        static const u8 nonce[12] = { 0,0,0,0,0,0,0,0x4a,0,0,0,0 };  /* RFC 8439 §2.3.2 */
        chacha_block(key, 1, nonce, buf);
        VCHECK("chacha20 block 2.3.2", buf, 64,
               "224f51f3401bd9e12fde276fb8631ded8c131f823d2c06e27e4fcaec9ef3cf788a3b0aa372600a92b57974cded2b9334794cba40c63e34cdea212c4cf07d41b7");
    }
    /* --- Poly1305 RFC 8439 §2.5.2 --- */
    {
        static const u8 key[32] = {
            0x85,0xd6,0xbe,0x78,0x57,0x55,0x6d,0x33,0x7f,0x44,0x52,0xfe,0x42,0xd5,0x06,0xa8,
            0x01,0x03,0x80,0x8a,0xfb,0x0d,0xb2,0xfd,0x4a,0xbf,0xf6,0xaf,0x41,0x49,0xf5,0x1b };
        const char *msg = "Cryptographic Forum Research Group";
        poly1305(key, (const u8 *)msg, 34, tag);
        VCHECK("poly1305 2.5.2", tag, 16, "a8061dc1305136c6c22b8baf0c0127a9");
    }
    /* --- AEAD RFC 8439 §2.8.2 --- */
    {
        static const u8 key[32] = {
            0x80,0x81,0x82,0x83,0x84,0x85,0x86,0x87,0x88,0x89,0x8a,0x8b,0x8c,0x8d,0x8e,0x8f,
            0x90,0x91,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0x9b,0x9c,0x9d,0x9e,0x9f };
        static const u8 nonce[12] = {
            0x07,0x00,0x00,0x00,0x40,0x41,0x42,0x43,0x44,0x45,0x46,0x47 };
        static const u8 aad[12] = {
            0x50,0x51,0x52,0x53,0xc0,0xc1,0xc2,0xc3,0xc4,0xc5,0xc6,0xc7 };
        const char *pt = "Ladies and Gentlemen of the class of '99: "
            "If I could offer you only one tip for the future, "
            "sunscreen would be it.";
        u32 plen = 114;
        u8 ct[128], tag2[16];
        chacha_xor(key, 1, nonce, (const u8 *)pt, ct, plen);
        VCHECK("aead ct 2.8.2", ct, 16, "d31a8d34648e60db7b86afbc53ef7ec2");
        aead_mac(tag2, key, nonce, aad, 12, ct, plen);
        VCHECK("aead tag 2.8.2", tag2, 16, "1ae10b594f09e26a7e902ecbd0600691");
        u8 back[128];
        chacha_xor(key, 1, nonce, ct, back, plen);
        for (u32 i = 0; i < plen; i++)
            if (back[i] != (u8)pt[i]) { fails++; break; }
    }

    /* --- HKDF-Expand-Label / 密钥日程烟测：同输入同输出 --- */
    {
        u8 s[32], k1[32], k2[32];
        for (int i = 0; i < 32; i++) s[i] = (u8)i;
        hkdf_expand_label(s, "key", (const u8 *)"", 0, k1, 32);
        hkdf_expand_label(s, "key", (const u8 *)"", 0, k2, 32);
        int diff = 0;
        for (int i = 0; i < 32; i++) if (k1[i] != k2[i]) diff = 1;
        if (diff) fails++;
        hkdf_expand_label(s, "iv", (const u8 *)"", 0, k2, 12);
        diff = 0;
        for (int i = 0; i < 12; i++) if (k1[i] != k2[i]) diff = 1;
        if (!diff) fails++;   /* 不同 label 必须出不同钥匙 */
    }

    return fails;
}

/* ============ 8. 宿主机联调入口（内核构建不含） ============ */
#ifdef TLS13_HOST_TEST
int main(int argc, char **argv) {
    int f = tls13_selftest();
    printf("tls13 selftest: %s (%d fails)\n", f ? "FAIL" : "ALL PASS", f);
    if (f) return f;

    /* v1.42 真握手对拍：本机 openssl s_server（默认 4433） */
    u16 port = 4433;
    if (argc > 1) port = (u16)atoi(argv[1]);
    static u8 resp[16384];
    u32 rlen = 0;
    const char *req = "GET / HTTP/1.0\r\n\r\n";
    int rc = tls13_client(0x7f000001, port, "localhost",
                          req, (u32)strlen(req), resp, sizeof resp, &rlen);
    printf("tls13_client rc=%d (%s) resp=%u bytes\n", rc,
           rc == 0 ? "OK" : rc == -1 ? "TCP" : rc == -2 ? "PARSE"
         : rc == -3 ? "HRR" : rc == -4 ? "FINISHED"
         : rc == -5 ? "AEAD" : "INTERNAL", rlen);
    if (rc == 0) {
        u32 show = rlen < 600 ? rlen : 600;
        for (u32 i = 0; i < show; i++) putchar(resp[i] ? resp[i] : '.');
        printf("\n");
    }
    return rc;
}
#endif
