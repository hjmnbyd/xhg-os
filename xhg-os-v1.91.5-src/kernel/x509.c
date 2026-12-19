/* ============================================================
 * kernel/x509.c — v1.47：X.509 证书链 RSA PKCS#1 v1.5 验签
 * ------------------------------------------------------------
 * v1.44 只验「第一张证书 × 单一 SWG 锚」，且密钥长度焊死
 * 2048 位。v1.45 升级为完整链验证：
 *   · 可变密钥长度：2048/3072/4096 位 RSA 全支持（大数函数
 *     全部带 limbs 参数，上限 X509_MAX_LIMBS=128 即 4096 位）
 *   · 多信任锚：SWG CA（沙箱出口）+ 公共 RSA 根（ISRG X1、
 *     DigiCert G2、Amazon CA1、GoDaddy G2）——只存模数，
 *     不存整证书，锚表住 .rodata 不占 BSS
 *     v1.47 收编 GTS Root R1 + Microsoft RSA Root CA 2017
 *     （两张均为 4096 位 SHA-384 自签根）
 *   · 证书链逐级验证：TLS 1.3 Certificate 消息里的
 *     leaf → intermediate → … → 末张，逐张用下一张的公钥
 *     验签，末张对锚表验签；全链每张都查有效期
 *   · RSA-2048/4096 验签：sig^65537 mod n，双倍加法模乘
 *     （4096 位一次验签约 18 次模乘 × 128 limb，握手期
 *     一次性开销可接受）
 *   · PKCS#1 v1.5 编码逐字节比对（0x00 01 FF..FF 00 || DigestInfo）
 *   · v1.47：SHA-256/384/512 三种签名哈希（按证书签名算法 OID
 *     选择 DigestInfo 前缀与哈希；SHA-512 块长 128 字节）
 *   · 有效期校验：notBefore <= now <= notAfter（内核走 CMOS 墙钟）
 * 边界：ECDSA 链、跨签名/链中锚、SHA-384/512 中间证书的
 *     签名算法虽已支持，但公共 CA 的中间链仍以 SHA-256 为主。
 * 宿主机联调：gcc -DX509_HOST_TEST 独立编译，对拍 openssl verify；
 *     -DX509_TEST_ANCHOR 额外收测试锚（Test Root 145/4096），
 *     仅供沙箱内核联调构建，正式构建不带。
 * ============================================================ */
#ifdef X509_HOST_TEST
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
typedef unsigned char u8;
typedef unsigned int  u32;
typedef unsigned long u64;
static void xcopy(void *d, const void *s, u32 n) { memcpy(d, s, n); }
static void xzero(void *d, u32 n) { memset(d, 0, n); }
static void *x509_alloc(u32 n) { return malloc(n); }
static void x509_free(void *p) { free(p); }
static u64 x509_now(void) { return (u64)time(0); }
#define X509_DBGP(...) printf(__VA_ARGS__)
/* 宿主机：同一份 FIPS 180-4 实现（与 tls13.c HOST_TEST 桩一致） */
static const u32 HOST_K[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
#define X509_ROTR(x,n) (((x) >> (n)) | ((x) << (32 - (n))))
static void host_sha_block(u32 st[8], const u8 b[64]) {
    u32 w[64];
    for (int i = 0; i < 16; i++)
        w[i] = ((u32)b[i*4] << 24) | ((u32)b[i*4+1] << 16) |
               ((u32)b[i*4+2] << 8) | (u32)b[i*4+3];
    for (int i = 16; i < 64; i++) {
        u32 s0 = X509_ROTR(w[i-15],7) ^ X509_ROTR(w[i-15],18) ^ (w[i-15] >> 3);
        u32 s1 = X509_ROTR(w[i-2],17) ^ X509_ROTR(w[i-2],19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    u32 a=st[0],b2=st[1],c=st[2],d=st[3],e=st[4],f=st[5],g=st[6],h=st[7];
    for (int i = 0; i < 64; i++) {
        u32 S1 = X509_ROTR(e,6) ^ X509_ROTR(e,11) ^ X509_ROTR(e,25);
        u32 ch = (e & f) ^ (~e & g);
        u32 t1 = h + S1 + ch + HOST_K[i] + w[i];
        u32 S0 = X509_ROTR(a,2) ^ X509_ROTR(a,13) ^ X509_ROTR(a,22);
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
/* v1.47：宿主分支 SHA-384/512 副本（与 kernel/crypto.c 同一实现） */
static const unsigned long long HOST_K512[80] = {
    0x428a2f98d728ae22ull,0x7137449123ef65cdull,0xb5c0fbcfec4d3b2full,0xe9b5dba58189dbbcull,
    0x3956c25bf348b538ull,0x59f111f1b605d019ull,0x923f82a4af194f9bull,0xab1c5ed5da6d8118ull,
    0xd807aa98a3030242ull,0x12835b0145706fbeull,0x243185be4ee4b28cull,0x550c7dc3d5ffb4e2ull,
    0x72be5d74f27b896full,0x80deb1fe3b1696b1ull,0x9bdc06a725c71235ull,0xc19bf174cf692694ull,
    0xe49b69c19ef14ad2ull,0xefbe4786384f25e3ull,0x0fc19dc68b8cd5b5ull,0x240ca1cc77ac9c65ull,
    0x2de92c6f592b0275ull,0x4a7484aa6ea6e483ull,0x5cb0a9dcbd41fbd4ull,0x76f988da831153b5ull,
    0x983e5152ee66dfabull,0xa831c66d2db43210ull,0xb00327c898fb213full,0xbf597fc7beef0ee4ull,
    0xc6e00bf33da88fc2ull,0xd5a79147930aa725ull,0x06ca6351e003826full,0x142929670a0e6e70ull,
    0x27b70a8546d22ffcull,0x2e1b21385c26c926ull,0x4d2c6dfc5ac42aedull,0x53380d139d95b3dfull,
    0x650a73548baf63deull,0x766a0abb3c77b2a8ull,0x81c2c92e47edaee6ull,0x92722c851482353bull,
    0xa2bfe8a14cf10364ull,0xa81a664bbc423001ull,0xc24b8b70d0f89791ull,0xc76c51a30654be30ull,
    0xd192e819d6ef5218ull,0xd69906245565a910ull,0xf40e35855771202aull,0x106aa07032bbd1b8ull,
    0x19a4c116b8d2d0c8ull,0x1e376c085141ab53ull,0x2748774cdf8eeb99ull,0x34b0bcb5e19b48a8ull,
    0x391c0cb3c5c95a63ull,0x4ed8aa4ae3418acbull,0x5b9cca4f7763e373ull,0x682e6ff3d6b2b8a3ull,
    0x748f82ee5defb2fcull,0x78a5636f43172f60ull,0x84c87814a1f0ab72ull,0x8cc702081a6439ecull,
    0x90befffa23631e28ull,0xa4506cebde82bde9ull,0xbef9a3f7b2c67915ull,0xc67178f2e372532bull,
    0xca273eceea26619cull,0xd186b8c721c0c207ull,0xeada7dd6cde0eb1eull,0xf57d4f7fee6ed178ull,
    0x06f067aa72176fbaull,0x0a637dc5a2c898a6ull,0x113f9804bef90daeull,0x1b710b35131c471bull,
    0x28db77f523047d84ull,0x32caab7b40c72493ull,0x3c9ebe0a15c9bebcull,0x431d67c49c100d4cull,
    0x4cc5d4becb3e42b6ull,0x597f299cfc657e2aull,0x5fcb6fab3ad6faecull,0x6c44198c4a475817ull };
#define X509_ROTR64(x,n) (((x) >> (n)) | ((x) << (64 - (n))))
static void host_sha512_block(unsigned long long st[8], const u8 b[128]) {
    unsigned long long w[80];
    for (int i = 0; i < 16; i++)
        w[i] = ((unsigned long long)b[i*8] << 56) | ((unsigned long long)b[i*8+1] << 48) |
               ((unsigned long long)b[i*8+2] << 40) | ((unsigned long long)b[i*8+3] << 32) |
               ((unsigned long long)b[i*8+4] << 24) | ((unsigned long long)b[i*8+5] << 16) |
               ((unsigned long long)b[i*8+6] << 8)  | (unsigned long long)b[i*8+7];
    for (int i = 16; i < 80; i++) {
        unsigned long long s0 = X509_ROTR64(w[i-15],1) ^ X509_ROTR64(w[i-15],8) ^ (w[i-15] >> 7);
        unsigned long long s1 = X509_ROTR64(w[i-2],19) ^ X509_ROTR64(w[i-2],61) ^ (w[i-2] >> 6);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    unsigned long long a=st[0],b2=st[1],c=st[2],d=st[3],e=st[4],f=st[5],g=st[6],h=st[7];
    for (int i = 0; i < 80; i++) {
        unsigned long long S1 = X509_ROTR64(e,14) ^ X509_ROTR64(e,18) ^ X509_ROTR64(e,41);
        unsigned long long ch = (e & f) ^ (~e & g);
        unsigned long long t1 = h + S1 + ch + HOST_K512[i] + w[i];
        unsigned long long S0 = X509_ROTR64(a,28) ^ X509_ROTR64(a,34) ^ X509_ROTR64(a,39);
        unsigned long long mj = (a & b2) ^ (a & c) ^ (b2 & c);
        unsigned long long t2 = S0 + mj;
        h=g; g=f; f=e; e=d+t1; d=c; c=b2; b2=a; a=t1+t2;
    }
    st[0]+=a; st[1]+=b2; st[2]+=c; st[3]+=d; st[4]+=e; st[5]+=f; st[6]+=g; st[7]+=h;
}
static void host_sha512_core(const u8 *data, u32 len, u8 *digest, u32 out_len,
                             const unsigned long long iv[8]) {
    unsigned long long st[8];
    for (int i = 0; i < 8; i++) st[i] = iv[i];
    u8 tail[256];
    u32 full = len / 128;                        /* SHA-512 块长 128 字节 */
    for (u32 i = 0; i < full; i++) host_sha512_block(st, data + i*128);
    u32 rem = len - full*128;
    for (u32 i = 0; i < rem; i++) tail[i] = data[full*128+i];
    tail[rem] = 0x80;
    u32 padded = (rem + 1 <= 112) ? 128 : 256;
    for (u32 i = rem+1; i < padded; i++) tail[i] = 0;
    u64 bits = (u64)len * 8;
    for (int i = 0; i < 8; i++) tail[padded-1-i] = (u8)(bits >> (8*i));
    host_sha512_block(st, tail);
    if (padded == 256) host_sha512_block(st, tail + 128);
    for (u32 i = 0; i < out_len / 8; i++) {
        digest[i*8]   = (u8)(st[i] >> 56); digest[i*8+1] = (u8)(st[i] >> 48);
        digest[i*8+2] = (u8)(st[i] >> 40); digest[i*8+3] = (u8)(st[i] >> 32);
        digest[i*8+4] = (u8)(st[i] >> 24); digest[i*8+5] = (u8)(st[i] >> 16);
        digest[i*8+6] = (u8)(st[i] >> 8);  digest[i*8+7] = (u8)st[i];
    }
}
static const unsigned long long HOST_IV384[8] = {
    0xcbbb9d5dc1059ed8ull,0x629a292a367cd507ull,0x9159015a3070dd17ull,0x152fecd8f70e5939ull,
    0x67332667ffc00b31ull,0x8eb44a8768581511ull,0xdb0c2e0d64f98fa7ull,0x47b5481dbefa4fa4ull };
static const unsigned long long HOST_IV512[8] = {
    0x6a09e667f3bcc908ull,0xbb67ae8584caa73bull,0x3c6ef372fe94f82bull,0xa54ff53a5f1d36f1ull,
    0x510e527fade682d1ull,0x9b05688c2b3e6c1full,0x1f83d9abfb41bd6bull,0x5be0cd19137e2179ull };
static void sha384(const u8 *data, u32 len, u8 digest[48]) {
    host_sha512_core(data, len, digest, 48, HOST_IV384);
}
static void sha512(const u8 *data, u32 len, u8 digest[64]) {
    host_sha512_core(data, len, digest, 64, HOST_IV512);
}
#else
#include "kernel.h"
/* 内核无 memcpy：自带字节拷贝/清零（与 tls13.c 各自 static，互不冲突） */
static void xcopy(u8 *d, const u8 *s, u32 n) { while (n--) *d++ = *s++; }
static void xzero(u8 *d, u32 n) { while (n--) *d++ = 0; }
static void *x509_alloc(u32 n) { return kmalloc(n); }
static void x509_free(void *p) { kfree(p); }
static u64 x509_now(void) { return rtc_wall_secs(); }
#define X509_DBGP(...) ((void)0)
#endif

/* ---- 错误码（负数，tls13.c 映射为 TLS13_E_CERT） ---- */
#define X509_OK          0
#define X509_E_FORMAT  (-1)   /* DER 结构不合预期 / 链超深 */
#define X509_E_ALG     (-2)   /* 签名/公钥算法不是 RSA PKCS#1 SHA-256 */
#define X509_E_SIG     (-3)   /* 验签不符（签名或哈希对不上/无锚匹配） */
#define X509_E_EXPIRED (-4)   /* 超出有效期 */
#define X509_E_MEM     (-5)   /* 缓冲/内存不足 */
#ifndef X509_E_HOST
#define X509_E_HOST    (-6)   /* v1.46：证书与连接主机名不匹配（SAN 核对） */
#endif

/* ---- 可变密钥长度：上限 4096 位（128 × u32 limb） ---- */
#define X509_MAX_LIMBS 128
#define X509_MAX_CHAIN 8      /* 链深上限（leaf + 中间证书数） */

/* ---- 信任锚表（自签根公钥，e 全部 65537）----
 * 模数按小端 u32 limb 存储（limb[0] 最低位）。
 * 覆盖：沙箱出口 SWG CA + 常见公共 RSA/SHA-256 根。 */
static const u32 anchor_swg[64] = {
    0x59169675,0x99b5e6aa,0x03f578c8,0xe0f89c57,0x6760702b,0x557ed5e0,0xd118e618,0x8d59e110,0x62374823,0x1179e278,0x11adae88,0xf3b92fc9,0x72cbb44c,0xa7661940,0xd06e6445,0x180876f7,0xfe495994,0x42ae2116,0xc1299ea2,0x69cd03ed,0x0ad2c185,0x356565ed,0xc75ce8ec,0x9a3e541c,0x11846f0e,0x3af25b66,0xcb9ce9e6,0xf5494e03,0x6fc14a09,0x1dd902e5,0x53a46d90,0xe4394a70,0x2ef16330,0x9d460856,0xc9e28b99,0xf10abcb1,0xc9be8cc8,0xebbe4ddc,0x273a86f1,0x2a563af7,0x7509cc9d,0xd3ec84a7,0x340fd98f,0x1c9990b9,0xd24219c3,0xf1127736,0xc1b033bf,0x9dc5d9a7,0xafd9cadf,0x0faa9425,0xb7948050,0x92791bbe,0xa5949709,0x88dc5f9f,0xc3757288,0xc7841a68,0xdeedbeff,0x3938f3f5,0xf2e7c5c7,0x2ff21419,0x9e48945a,0xad18e1b2,0xbc6c00c8,0xb702cd6c
};
static const u32 anchor_autocert_swg[64] = {
    0x01e6c4cf,0xdb5afeca,0xeba2688b,0x1106d02c,0xbdbe8eb1,0x10d762d1,0xdba628d7,0xcf88ab89,0xdd06ba66,0x68909f2e,0x27ae56d0,0x80957948,0xaf5452bc,0xaa860f12,0x68fad490,0x74bed404,0x82e39114,0x7bf9a544,0x9224fff8,0x3ef78193,0x0a7f8caa,0x545484b7,0x4f6ada65,0xe46df94c,0x7a85d6bf,0x737852ad,0xd60fe62c,0xd52fbe41,0x47d4106a,0xa25b8a3a,0x3144f462,0x45133e32,0x1c1e4cb5,0x56a70c4e,0xb366952f,0xf6fa458f,0x70b35793,0xd336ff07,0x32ec0cb6,0x2d8d114b,0x0a31264d,0x38cd1f0d,0xd3817a32,0x6cdf8ce2,0x82b79786,0xa61d3419,0xeadae6be,0x2f9a6680,0x01191f3a,0x03f63a3b,0x03fd50ff,0xc8b42723,0x52261745,0x3541159b,0x56a9a92e,0x286ac252,0x4845c59a,0x8d1d75da,0x9a6cf2e8,0x1dd1eb44,0xc4b24ae1,0x1d896a47,0xd1319799,0xc76c15aa
};
static const u32 anchor_isrg_x1[128] = {
   0xf533434fu, 0x6effbc64u, 0xc6dd2751u, 0xe6d98b3au, 0x7088ad4eu, 0x79fe18e7u,
   0xd0275de1u, 0x1542d422u, 0xfff7dbe2u, 0x2b0d0a28u, 0xf364dec8u, 0x198feb38u,
   0x1f6aa53du, 0x769a76bfu, 0x482a88dcu, 0x863b46a8u, 0xb6f0a87cu, 0x05f11bc2u,
   0x0341a1d6u, 0x041ba283u, 0xccbabd83u, 0xa2a32982u, 0xa67d608au, 0xb7823b98u,
   0x30305c48u, 0xb407bac1u, 0xd45b7136u, 0x0108d030u, 0x74e78e1fu, 0x9374b3cau,
   0x50137c43u, 0xfcc6eae0u, 0x4b730512u, 0x3e7b4a1cu, 0xd02f05b2u, 0x0b038f8du,
   0x3e517815u, 0x057859edu, 0x7d72a712u, 0x6e863b9eu, 0xb5a73a51u, 0x1f46a199u,
   0x5aa34c40u, 0x24c911a7u, 0x3edd26f5u, 0x41293e59u, 0xd689c506u, 0x689d7f72u,
   0xceac595eu, 0x6e4737bau, 0xa8096477u, 0x6cd298c1u, 0x352f2817u, 0xd5bd121fu,
   0x0a0fd8dfu, 0xac017695u, 0x2ad641e9u, 0x81dd05b4u, 0xf94905d8u, 0x1d9bbc03u,
   0xfb0e72b1u, 0x0d36759eu, 0xe7e23796u, 0x8f360895u, 0xe5020798u, 0xf7a8f7c7u,
   0x8e16fbb7u, 0x0eded910u, 0xc5d010e1u, 0xa49a2f26u, 0x6279e6dbu, 0x76ef3b90u,
   0x5c34796cu, 0x9881e189u, 0x2ee26f5bu, 0xf46371ecu, 0xac870794u, 0xa36151deu,
   0x4a8c3f89u, 0x19bf10b3u, 0xec13d9eeu, 0xa0e15324u, 0x708d0329u, 0x4c12250cu,
   0xb27b4ae0u, 0xb5772ef4u, 0xcf0be8ffu, 0x8e114b7eu, 0xeb164fc2u, 0xddda63abu,
   0x3cfa8faeu, 0x1b75f230u, 0x7b037021u, 0x2fd0388du, 0x8074b6dau, 0xd149578cu,
   0x0a6f832eu, 0xe838ae4fu, 0x99482353u, 0xd347977cu, 0x7e94039fu, 0x4b8fb799u,
   0xe680aee2u, 0x06f3e4c0u, 0xbfad2922u, 0x8f7e3c70u, 0x4a66666cu, 0x8a867169u,
   0x219a4bc1u, 0xb8ff12f1u, 0xdd79dfb3u, 0x3cba48f5u, 0x217ed133u, 0xd2ea319bu,
   0x126bbf1fu, 0xb163fd14u, 0x6c4493b6u, 0xdbde6886u, 0xf6004f28u, 0xfef56a6eu,
   0xf775c2a2u, 0xe657a078u, 0x908c6e3cu, 0xdcb7df38u, 0x281c87beu, 0x9b9e2b57u,
   0xf41437f3u, 0xade82473u
};
static const u32 anchor_digicert_g2[64] = {
   0x33832985u, 0xbb9cc5b1u, 0xa649a1bau, 0xaf0f450cu, 0x8921344du, 0x76c38714u,
   0x14143d46u, 0x6728f673u, 0x83a50ac4u, 0x83e510bcu, 0xe621cafdu, 0x09be17a1u,
   0x50d18f1eu, 0x4a060c8cu, 0x7392d316u, 0x7c829dcdu, 0x274a5714u, 0xfd4c558cu,
   0xb29530b4u, 0x45f0f6a9u, 0x23bb4c6du, 0x8f95b3b4u, 0xac5507a9u, 0xfb494bb4u,
   0x6ddd77e3u, 0x2d96e349u, 0x9549f335u, 0x1dab9504u, 0x5d1bcd8cu, 0xb5f357e8u,
   0xe992326bu, 0xf2bae9b4u, 0x61069c8fu, 0xf76790abu, 0x4f214918u, 0x609260ffu,
   0xe99b6b00u, 0x99a4b625u, 0xb8ad3ad4u, 0xa52fe4a9u, 0x2cd2bd2eu, 0x434edd7bu,
   0x37aeec1fu, 0xe0cb9483u, 0x1edefdd7u, 0x1f19b1d7u, 0x6c30dcdau, 0xb79c631au,
   0x2005ac50u, 0x7ee05475u, 0x7ed6a3a8u, 0x44ba629au, 0xe85e0924u, 0x6bcfac2du,
   0xe6ab061au, 0x89913c7au, 0xf3aef23au, 0xc9fb88dbu, 0x8df51954u, 0xba210a08u,
   0x4a75ff46u, 0xb26890adu, 0xdc7b6bc9u, 0xbb37cd34u
};
static const u32 anchor_amazon_ca1[64] = {
   0x9ac8aa0du, 0x8e04ae6cu, 0x3e3b2426u, 0x80c4804cu, 0x40207f20u, 0x8723d63fu,
   0x67c80f9cu, 0x54e177e0u, 0x1bc5c71eu, 0xdbfb2d62u, 0xae50386fu, 0x02cb388au,
   0x69ffea95u, 0xf7715c5eu, 0x240e2d4bu, 0xcab4f29fu, 0xfab71daau, 0x4628b843u,
   0x8717f232u, 0x596ebb73u, 0x24f79ec4u, 0x7035d788u, 0x2d7d2d74u, 0xffd1e830u,
   0x91f948dcu, 0x54eba3c3u, 0xa14566bau, 0xc0308666u, 0x6f89a351u, 0xee94785eu,
   0x48673096u, 0xbad5a9f9u, 0x873958f8u, 0x3807dca2u, 0x47198f50u, 0xa6f9afecu,
   0x7ad080b2u, 0x2050066cu, 0x392ffab0u, 0xda9c9b35u, 0xb416fa74u, 0x45e1f9fdu,
   0xe54a56e4u, 0xfe8236a5u, 0x1d619ea4u, 0xd7b97638u, 0x4968b0deu, 0xf5b519f8u,
   0xc73eeb37u, 0xf4ee8823u, 0x0717364cu, 0x8ddb48c8u, 0x36ba01beu, 0x4eb2a4d0u,
   0xd3a0437au, 0xac022d86u, 0x7484012fu, 0x582160f9u, 0xf49968f7u, 0xd8d78876u,
   0x50747d6eu, 0x71af4780u, 0xca78d5e3u, 0xb2788071u
};
static const u32 anchor_godaddy_g2[64] = {
   0x46b3e047u, 0x49315c69u, 0x033c09ebu, 0xfccec41bu, 0xabb85f46u, 0xbf2ce758u,
   0x536d609du, 0x9fd4f9dbu, 0x9c88017du, 0x3f6eb1e8u, 0xb43b702au, 0x56270191u,
   0x43253402u, 0x32ec8562u, 0xfb4b5dccu, 0xcef18880u, 0x9e300a39u, 0x5d1eb69eu,
   0xc51ca9e9u, 0x819a0e29u, 0x23dfac3au, 0x2ca94396u, 0x1a44818cu, 0x51250561u,
   0xa4926269u, 0xfbb02b53u, 0x5d7cc87cu, 0xde0a3eebu, 0xd3dd4607u, 0xfa028cceu,
   0x1c60b438u, 0x18b7d3b2u, 0x6d368c11u, 0x22c88d69u, 0x0df30066u, 0x3b467c32u,
   0xc3a80494u, 0x1405caeau, 0x0bc3b619u, 0x156a7fdeu, 0xfaa2be8au, 0x3fa90383u,
   0x8213e4b6u, 0x744ea98du, 0xe5f935b6u, 0x8039517bu, 0xfcf31675u, 0x6be28007u,
   0xe7ab1956u, 0x2f593022u, 0xeef4fa4fu, 0x053e074eu, 0xc73201b1u, 0xb4db7098u,
   0x841b4ea0u, 0x9f27eaf6u, 0xf1e68549u, 0x43013b84u, 0x13a6c520u, 0x58e92283u,
   0xa3f78049u, 0xf71bc918u, 0xf1fa5934u, 0xbf716208u
};

static const u32 anchor_gtsrootr1_n[128] = {
   0x37180595u, 0xc8ae7a98u, 0x00983d3au, 0xfe8141d8u, 0xcced1bf5u, 0xfaf4c1bau,
   0x24b0d671u, 0xd255136eu, 0x4b9cc43fu, 0xcb4bed39u, 0xd19705b9u, 0x5acd563cu,
   0x40e07e0du, 0xc76c483cu, 0x0d1611dau, 0x95b0a5b9u, 0x21b6a9b1u, 0x007f9aa8u,
   0x491400a2u, 0x7827de5eu, 0x13d75765u, 0x078a26dfu, 0xef3a66ecu, 0xbd296833u,
   0x5dd61693u, 0x145172deu, 0x32fc1063u, 0xe6befad8u, 0xdf912212u, 0x6f7b3ed6u,
   0xadcc77eau, 0xa203de31u, 0x3b0db18au, 0x0fb0a7d5u, 0x402bfd53u, 0xcf76c0edu,
   0xd8b38e45u, 0xce4be0b5u, 0xffd58ec3u, 0x81fa4ca5u, 0xa38f7d89u, 0x43aba76cu,
   0xb0407be7u, 0xea9f7c83u, 0xaace49b4u, 0x44d002ceu, 0x4e2af165u, 0x19a43225u,
   0x914b29ccu, 0xabd3aceau, 0xc5c58a55u, 0xbb8e0bb5u, 0xd1eb160au, 0x26efd601u,
   0x9557b4bdu, 0xdfb10e79u, 0x7687faecu, 0x7b5c77fau, 0x01f978fdu, 0x8afc63f9u,
   0x88fa3866u, 0xe89dc28au, 0xe682108du, 0xe1ca64f7u, 0xb448f972u, 0x29b3252au,
   0x99af32b5u, 0xe933bc52u, 0xcd92d320u, 0x7f84e04cu, 0x6cac1850u, 0xf687b335u,
   0xc00b5cbdu, 0x8fc0bc40u, 0x3d97c284u, 0x964f68aeu, 0xa756648fu, 0x75d69cebu,
   0xe07a8c2eu, 0x159609b2u, 0x833a882bu, 0x689453eeu, 0xfe96e83cu, 0x26e5a808u,
   0x28ad0f7fu, 0xb079a494u, 0x1a45033du, 0xb5d87e26u, 0x6d6c190eu, 0xc0df2ea6u,
   0x31f182c1u, 0xb007b09eu, 0x19d6af8fu, 0xbbbacf59u, 0xc27a888au, 0x48f04dc2u,
   0x0987bbcdu, 0x60e0cfd2u, 0xb4d23d2eu, 0x252307a1u, 0xdf9d6429u, 0xecfc0990u,
   0xc8186c4bu, 0x4eb113a3u, 0x4d1033e3u, 0xc65a470du, 0xeb68a6f4u, 0x7ef00a5eu,
   0x63dbd799u, 0xcba4b19cu, 0xabf82327u, 0x5ea7aa52u, 0xe9bc1289u, 0xefb9f2a3u,
   0xf9c597deu, 0xce841db1u, 0x2bf6b1f9u, 0xa38c4bf9u, 0x6a2e9797u, 0xfbe8dbbcu,
   0xf6f68c7fu, 0x32068271u, 0xfd82f97du, 0xa7403ca1u, 0x943eb795u, 0x9b3bdcbfu,
   0x1ee3a177u, 0xb611028bu,
};
static const u32 anchor_msrsaca2017_n[128] = {
   0x0e3d00a5u, 0x06c1ac7fu, 0x9839c408u, 0x798f905bu, 0xcd255832u, 0xd7ecf9abu,
   0x14b92aa8u, 0x890a54d4u, 0xceff23a2u, 0x45d967b3u, 0xe1126ac0u, 0x9cf9f281u,
   0xb0a66ac0u, 0xca55352cu, 0x52433af4u, 0x48c407f8u, 0xb897288fu, 0xdaaaea69u,
   0xd3740ad1u, 0x55fd1e0eu, 0xe3ab3bc6u, 0xd2d1d751u, 0x2286d9c9u, 0x1e56ae57u,
   0x12b59081u, 0x0f375ab7u, 0x6b13baacu, 0xcb0e0a50u, 0x94e14669u, 0x7bb9e3e3u,
   0x38c1d8e1u, 0x7690acfcu, 0x50c9344fu, 0xf9518e41u, 0xf433e0edu, 0xc4692298u,
   0xd4156b94u, 0x129f68b9u, 0xa2186557u, 0x5290ba5bu, 0x48659dafu, 0xebd545e6u,
   0x27725d87u, 0xca47d148u, 0x1c7d4b51u, 0x2ac82db1u, 0x8fd69abdu, 0x330c132bu,
   0x0f3853cbu, 0x7a204f6fu, 0xa45230b9u, 0xc2e68661u, 0x4b3fc4e3u, 0xcad513b3u,
   0x4483a4a5u, 0x9f1ea25eu, 0x13db4627u, 0xaf57f39eu, 0x3e55c428u, 0xda4d853bu,
   0xe798b094u, 0xe0357b64u, 0x30efef49u, 0x84951c68u, 0x45c86728u, 0x47557b8fu,
   0xbace4797u, 0xfbd489adu, 0xdca14b22u, 0xfd5e2080u, 0xa89787d7u, 0xadf5fe78u,
   0x4d4c1296u, 0x4dc8ff67u, 0x49bb145bu, 0x5af2c98cu, 0x283fc5c5u, 0x52615170u,
   0x7640b4cdu, 0xd33a823eu, 0x9a918c91u, 0x272aa1b4u, 0x5bc7a1fbu, 0x73f57833u,
   0xf206b69bu, 0x2ef94705u, 0x64e31aacu, 0x733b6680u, 0xbd95c7cdu, 0x6c03c005u,
   0x4b6bf823u, 0xc8c9b2deu, 0x5772bc3fu, 0xecfc3bd5u, 0xa4ddb3d9u, 0x704aae60u,
   0x26b0cac4u, 0x459dd8b2u, 0xb517e8d6u, 0xb685b51cu, 0x5c1746b9u, 0x94386550u,
   0xb3b61f50u, 0xfce5e96cu, 0x64353904u, 0x13908083u, 0x1d870792u, 0x0ede4b43u,
   0xac4a94adu, 0xcc95f97bu, 0xd0cc6d19u, 0x2de5f465u, 0x6890b682u, 0xbcbfc73bu,
   0x40825310u, 0x015d9c48u, 0xa3840257u, 0xfbe0e543u, 0x331da1a6u, 0xf8276750u,
   0x6f479168u, 0xa5ed786au, 0xdf4690c9u, 0x89f39936u, 0xbd4762c1u, 0x91160a95u,
   0x338c2995u, 0xca5bbe94u,
};

typedef struct { const u32 *n; u32 limbs; } x509_anchor;
static const x509_anchor anchors[] = {
    { anchor_swg,        64 },   /* Nautilus SWG CA（沙箱出口拓扑） */
    { anchor_autocert_swg, 64 },   /* v1.51：AutoCert SWG CA（bigmodel.cn 等域的 MITM 签发者） */
    { anchor_isrg_x1,   128 },   /* ISRG Root X1（Let's Encrypt，4096 位） */
    { anchor_digicert_g2, 64 },  /* DigiCert Global Root G2 */
    { anchor_amazon_ca1,  64 },  /* Amazon Root CA 1 */
    { anchor_godaddy_g2,  64 },  /* GoDaddy Root G2 */
    { anchor_gtsrootr1_n,  128 },  /* v1.47：GTS Root R1（Google，SHA-384 自签） */
    { anchor_msrsaca2017_n, 128 }, /* v1.47：Microsoft RSA Root CA 2017（SHA-384 自签） */
};
#define N_ANCHORS ((u32)(sizeof anchors / sizeof anchors[0]))

/* 测试锚：仅联调构建（-DX509_TEST_ANCHOR），正式构建不含 */
#ifdef X509_TEST_ANCHOR
static const u32 test_anchor145_n[64] = {
   0x850aa0dfu, 0x651dda10u, 0x635e8403u, 0x42de9f76u, 0x3d9fccf2u, 0x12c23221u,
   0x5d4c1084u, 0xc8c2fc22u, 0x3ad127c6u, 0x4827a24cu, 0xb6cf56ffu, 0xde88a12eu,
   0xcc33c1e0u, 0x15771f0cu, 0x14339aa9u, 0x074a9ad1u, 0x04d9f1f0u, 0x83c1621cu,
   0x983ed084u, 0x46bc1defu, 0xc09217c2u, 0xae16b236u, 0x81d5b0e0u, 0xa0bc4d2cu,
   0x58bf5561u, 0xf3373c4du, 0xe41e57eau, 0xbb94201fu, 0xd31f27c2u, 0x94b1e3cdu,
   0x5dee01b6u, 0x11523690u, 0x72797a38u, 0xa0ea8fc7u, 0xf1eab409u, 0xcbb5fe7du,
   0xac7a2293u, 0x86753e78u, 0x047e8419u, 0x483f8051u, 0x4ac46f49u, 0xf1385130u,
   0x8ccc8895u, 0xba490720u, 0xf89b4768u, 0x8e6afed3u, 0x4a54778eu, 0x33ceef98u,
   0x633c30cdu, 0xad758dfau, 0xdf19b740u, 0x2219a439u, 0xd16fea2eu, 0x059014b2u,
   0x785a7552u, 0xd1f457fcu, 0xd9cf192au, 0xc2595c43u, 0x3e4abdf0u, 0xd37fa81cu,
   0xc3ba4bcfu, 0xb0f8eff5u, 0x66a40c59u, 0xcab64a33u
};
static const u32 test_anchor4096_n[128] = {
   0xff5514c1u, 0x44c9a08bu, 0x747af3e3u, 0x1f3753acu, 0x58a63e1fu, 0x96dbd938u,
   0xbaccf742u, 0x99b5c7e5u, 0x14671d95u, 0x0ef2c834u, 0x18857018u, 0xf077766eu,
   0xf4581c20u, 0x9ab249dbu, 0x9c2dc281u, 0xfc49285eu, 0x4d523a94u, 0x3bc15cf1u,
   0x5ece54f8u, 0x6c2e6a6bu, 0x32462ce7u, 0x3696c86fu, 0xb26129bbu, 0x05ef66cfu,
   0xe2996e2eu, 0x8ee32a59u, 0xf6ceb688u, 0x182c9ec4u, 0xfd802e0eu, 0xc5c6592cu,
   0xca46a785u, 0x082e8f41u, 0x34883a93u, 0x584a0612u, 0xa915e3ccu, 0x38ebfae8u,
   0x55468cbcu, 0x99acf0c1u, 0x7d01c44cu, 0x2d86acf8u, 0x733bb099u, 0x8ecd0944u,
   0xad49f6c4u, 0xc4496d7eu, 0x514a7438u, 0xf81a885eu, 0xd6cdbc0du, 0x5736feaeu,
   0x92e7951du, 0xfa69e28eu, 0x8ec4abe8u, 0x67d0a16bu, 0xb42b25c4u, 0xa6d714c7u,
   0x929344cau, 0x330b580cu, 0x14ab23e3u, 0x8c88a8e1u, 0xf6b7780cu, 0x61dc0436u,
   0xbf008af2u, 0xbb8f5c03u, 0x306148d2u, 0xd36679e7u, 0x02426db2u, 0xf4ca99d7u,
   0xcee5bd24u, 0x338ccff9u, 0xc6c11385u, 0x25498bfbu, 0x9e8b617cu, 0x733d3ad1u,
   0x312af286u, 0x9357a63bu, 0xfe3edc7au, 0x559ae8e0u, 0x75195776u, 0xba3228b6u,
   0x7052daaau, 0xfece12ecu, 0x44382f78u, 0x66bb73a1u, 0xcbcbc077u, 0xbf20a24eu,
   0x46ae3cdbu, 0xb16dfafbu, 0x4944c87au, 0xecf9e3b9u, 0x61ec9055u, 0x4b4a4359u,
   0x74896f40u, 0x7fb138b4u, 0x95fa7355u, 0xc7b4e2fcu, 0xd4a9b58cu, 0xcbe60d76u,
   0xf80cd1c6u, 0x422ae48au, 0x7051497du, 0x78ed05aeu, 0x8a88ca45u, 0x2152466du,
   0x7279baacu, 0x76117d20u, 0x942daed5u, 0x76c56cc1u, 0xdd5e256au, 0x18ebb43du,
   0xbdf638d1u, 0x5c913c4bu, 0x4997e9a9u, 0xe4d40dd8u, 0xbfa32dd6u, 0xc55eb982u,
   0xa5e04c1fu, 0x6234e638u, 0x88c84f75u, 0xda2e3b83u, 0x58ff1066u, 0xb6ab9837u,
   0x29536fa6u, 0x03fed7c5u, 0xa0a29606u, 0xe6fe7e40u, 0xa3e19e96u, 0x0e0c6a87u,
   0x2ebed587u, 0xc74b8bc8u
};
static const u32 test_anchor_local_n[64] = {
   0x43555d4fu, 0xb6d0467cu, 0x9cec9bd0u, 0x52924a2eu, 0x30943bb9u, 0xb09c0dddu,
   0x7da4f123u, 0x651775b3u, 0x9b3cb1ebu, 0xe57864e6u, 0xdf76c42du, 0xc3ca8154u,
   0x1ac70eecu, 0x5346abc8u, 0x4b7fc4e8u, 0x97f223c1u, 0x668b3097u, 0x719cba8au,
   0xb877872fu, 0x04afaaa4u, 0x6fee3059u, 0x67138b49u, 0x27edb3d8u, 0xec0c780fu,
   0x169ad23cu, 0x6338c52eu, 0x83c4280bu, 0x6c43e44du, 0x105a1b5bu, 0xa31f52ecu,
   0x953a00f4u, 0x982babd5u, 0xe8d48cdeu, 0x08636bdfu, 0x18817846u, 0xefedc569u,
   0x1000317fu, 0x05e0f8c6u, 0x3fea1e5eu, 0xdac390adu, 0x90898f32u, 0x4aafec43u,
   0x9ccc982du, 0x4ed96e63u, 0xc021a8a1u, 0x49210eacu, 0x8af7e9f4u, 0xcf14bc3eu,
   0xee53ee82u, 0x1a11b4d1u, 0x26ad5cb5u, 0x99a66c76u, 0x3637a1fcu, 0x7ffa7f55u,
   0x517d2da6u, 0x989d85d2u, 0x3cadc8abu, 0x91bcfb76u, 0xbacf3fb0u, 0x7d01e3ecu,
   0x9b6e1370u, 0x025b19c3u, 0x2a3b73dcu, 0xd6f3fde6u
};
static const x509_anchor test_anchors[] = {
    { test_anchor145_n,   64 },   /* Test Root 145（沙箱 s_server 联调） */
    { test_anchor4096_n, 128 },   /* Test Root 4096（4096 位路径联调） */
    { test_anchor_local_n, 64 },  /* Test Root Local（v1.51 会话恢复联调） */
};
#define N_TEST_ANCHORS ((u32)(sizeof test_anchors / sizeof test_anchors[0]))
#endif

/* ---- 内嵌根证书 DER（自测 KAT：用 SWG 锚公钥验根自签名） ---- */
static const u8 root_der[] = {
    0x30,0x82,0x03,0xbb,0x30,0x82,0x02,0xa3,0xa0,0x03,0x02,0x01,0x02,0x02,0x09,0x00,
    0x82,0x8a,0x4a,0x34,0x1d,0x0f,0x04,0x64,0x30,0x0d,0x06,0x09,0x2a,0x86,0x48,0x86,
    0xf7,0x0d,0x01,0x01,0x0b,0x05,0x00,0x30,0x73,0x31,0x0b,0x30,0x09,0x06,0x03,0x55,
    0x04,0x06,0x13,0x02,0x43,0x4e,0x31,0x11,0x30,0x0f,0x06,0x03,0x55,0x04,0x08,0x0c,
    0x08,0x5a,0x68,0x65,0x6a,0x69,0x61,0x6e,0x67,0x31,0x11,0x30,0x0f,0x06,0x03,0x55,
    0x04,0x07,0x0c,0x08,0x48,0x61,0x6e,0x67,0x7a,0x68,0x6f,0x75,0x31,0x16,0x30,0x14,
    0x06,0x03,0x55,0x04,0x0a,0x0c,0x0d,0x41,0x6e,0x74,0x20,0x46,0x69,0x6e,0x61,0x6e,
    0x63,0x69,0x61,0x6c,0x31,0x0c,0x30,0x0a,0x06,0x03,0x55,0x04,0x0b,0x0c,0x03,0x54,
    0x4e,0x54,0x31,0x18,0x30,0x16,0x06,0x03,0x55,0x04,0x03,0x0c,0x0f,0x4e,0x61,0x75,
    0x74,0x69,0x6c,0x75,0x73,0x20,0x53,0x57,0x47,0x20,0x43,0x41,0x30,0x20,0x17,0x0d,
    0x32,0x30,0x30,0x37,0x31,0x39,0x30,0x31,0x35,0x38,0x31,0x37,0x5a,0x18,0x0f,0x32,
    0x31,0x32,0x30,0x30,0x36,0x32,0x35,0x30,0x31,0x35,0x38,0x31,0x37,0x5a,0x30,0x73,
    0x31,0x0b,0x30,0x09,0x06,0x03,0x55,0x04,0x06,0x13,0x02,0x43,0x4e,0x31,0x11,0x30,
    0x0f,0x06,0x03,0x55,0x04,0x08,0x0c,0x08,0x5a,0x68,0x65,0x6a,0x69,0x61,0x6e,0x67,
    0x31,0x11,0x30,0x0f,0x06,0x03,0x55,0x04,0x07,0x0c,0x08,0x48,0x61,0x6e,0x67,0x7a,
    0x68,0x6f,0x75,0x31,0x16,0x30,0x14,0x06,0x03,0x55,0x04,0x0a,0x0c,0x0d,0x41,0x6e,
    0x74,0x20,0x46,0x69,0x6e,0x61,0x6e,0x63,0x69,0x61,0x6c,0x31,0x0c,0x30,0x0a,0x06,
    0x03,0x55,0x04,0x0b,0x0c,0x03,0x54,0x4e,0x54,0x31,0x18,0x30,0x16,0x06,0x03,0x55,
    0x04,0x03,0x0c,0x0f,0x4e,0x61,0x75,0x74,0x69,0x6c,0x75,0x73,0x20,0x53,0x57,0x47,
    0x20,0x43,0x41,0x30,0x82,0x01,0x22,0x30,0x0d,0x06,0x09,0x2a,0x86,0x48,0x86,0xf7,
    0x0d,0x01,0x01,0x01,0x05,0x00,0x03,0x82,0x01,0x0f,0x00,0x30,0x82,0x01,0x0a,0x02,
    0x82,0x01,0x01,0x00,0xb7,0x02,0xcd,0x6c,0xbc,0x6c,0x00,0xc8,0xad,0x18,0xe1,0xb2,
    0x9e,0x48,0x94,0x5a,0x2f,0xf2,0x14,0x19,0xf2,0xe7,0xc5,0xc7,0x39,0x38,0xf3,0xf5,
    0xde,0xed,0xbe,0xff,0xc7,0x84,0x1a,0x68,0xc3,0x75,0x72,0x88,0x88,0xdc,0x5f,0x9f,
    0xa5,0x94,0x97,0x09,0x92,0x79,0x1b,0xbe,0xb7,0x94,0x80,0x50,0x0f,0xaa,0x94,0x25,
    0xaf,0xd9,0xca,0xdf,0x9d,0xc5,0xd9,0xa7,0xc1,0xb0,0x33,0xbf,0xf1,0x12,0x77,0x36,
    0xd2,0x42,0x19,0xc3,0x1c,0x99,0x90,0xb9,0x34,0x0f,0xd9,0x8f,0xd3,0xec,0x84,0xa7,
    0x75,0x09,0xcc,0x9d,0x2a,0x56,0x3a,0xf7,0x27,0x3a,0x86,0xf1,0xeb,0xbe,0x4d,0xdc,
    0xc9,0xbe,0x8c,0xc8,0xf1,0x0a,0xbc,0xb1,0xc9,0xe2,0x8b,0x99,0x9d,0x46,0x08,0x56,
    0x2e,0xf1,0x63,0x30,0xe4,0x39,0x4a,0x70,0x53,0xa4,0x6d,0x90,0x1d,0xd9,0x02,0xe5,
    0x6f,0xc1,0x4a,0x09,0xf5,0x49,0x4e,0x03,0xcb,0x9c,0xe9,0xe6,0x3a,0xf2,0x5b,0x66,
    0x11,0x84,0x6f,0x0e,0x9a,0x3e,0x54,0x1c,0xc7,0x5c,0xe8,0xec,0x35,0x65,0x65,0xed,
    0x0a,0xd2,0xc1,0x85,0x69,0xcd,0x03,0xed,0xc1,0x29,0x9e,0xa2,0x42,0xae,0x21,0x16,
    0xfe,0x49,0x59,0x94,0x18,0x08,0x76,0xf7,0xd0,0x6e,0x64,0x45,0xa7,0x66,0x19,0x40,
    0x72,0xcb,0xb4,0x4c,0xf3,0xb9,0x2f,0xc9,0x11,0xad,0xae,0x88,0x11,0x79,0xe2,0x78,
    0x62,0x37,0x48,0x23,0x8d,0x59,0xe1,0x10,0xd1,0x18,0xe6,0x18,0x55,0x7e,0xd5,0xe0,
    0x67,0x60,0x70,0x2b,0xe0,0xf8,0x9c,0x57,0x03,0xf5,0x78,0xc8,0x99,0xb5,0xe6,0xaa,
    0x59,0x16,0x96,0x75,0x02,0x03,0x01,0x00,0x01,0xa3,0x50,0x30,0x4e,0x30,0x1d,0x06,
    0x03,0x55,0x1d,0x0e,0x04,0x16,0x04,0x14,0x2a,0x99,0xd7,0xc1,0xe8,0xc8,0x38,0xd5,
    0xc2,0xf1,0x9f,0xe4,0x04,0xbc,0xd2,0xaf,0x9e,0xd5,0xe7,0x87,0x30,0x1f,0x06,0x03,
    0x55,0x1d,0x23,0x04,0x18,0x30,0x16,0x80,0x14,0x2a,0x99,0xd7,0xc1,0xe8,0xc8,0x38,
    0xd5,0xc2,0xf1,0x9f,0xe4,0x04,0xbc,0xd2,0xaf,0x9e,0xd5,0xe7,0x87,0x30,0x0c,0x06,
    0x03,0x55,0x1d,0x13,0x04,0x05,0x30,0x03,0x01,0x01,0xff,0x30,0x0d,0x06,0x09,0x2a,
    0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x0b,0x05,0x00,0x03,0x82,0x01,0x01,0x00,0x66,
    0x0e,0x3b,0x60,0x4d,0x6c,0xe2,0xdc,0x16,0x6d,0x6a,0x05,0x47,0x39,0x60,0x44,0xd9,
    0x42,0xea,0x5e,0xf6,0x24,0x10,0x5a,0xa9,0xc4,0x65,0xb5,0x24,0x7d,0x6f,0xf3,0x2d,
    0x79,0x96,0xe0,0x04,0x8a,0xdb,0xf0,0xda,0xe2,0x95,0xfb,0x0a,0x04,0x90,0x31,0xd6,
    0xd3,0xbd,0x2f,0x53,0xa6,0x4a,0xaa,0xff,0x1a,0x5a,0xbc,0x0b,0x3c,0x1a,0xd4,0x5d,
    0x44,0xa4,0x3d,0x62,0x95,0x2d,0x17,0xe0,0x79,0x97,0xcf,0xb1,0x0b,0x21,0x2d,0xc7,
    0x81,0x2c,0x7d,0xc9,0x9d,0xb4,0x97,0xd1,0x29,0x42,0x18,0xce,0xa2,0xbf,0x34,0x9c,
    0x64,0xf5,0x42,0x63,0x7d,0xc5,0x20,0x72,0x3a,0x90,0x98,0xf5,0x88,0x40,0x53,0xbf,
    0x0e,0x03,0x2e,0xd8,0x8e,0xb0,0x8f,0xe7,0x95,0x40,0xb0,0x42,0x03,0xa0,0x24,0x5f,
    0x6a,0xaa,0xef,0xbe,0x98,0x79,0x33,0x90,0xf2,0xb9,0xe7,0x1e,0x1b,0xab,0x9f,0xcc,
    0xdb,0xd4,0x2d,0x0b,0x7b,0x3b,0xbd,0xe0,0x28,0xb4,0xd5,0xd7,0xe9,0x4a,0xa2,0x31,
    0x20,0x14,0xd2,0x24,0x1d,0x87,0xf6,0xea,0x57,0x28,0x5f,0x67,0x55,0xa9,0x87,0x22,
    0x39,0x8e,0x95,0xba,0xa0,0x45,0xf7,0x00,0x26,0xe3,0xa3,0xfc,0x14,0x19,0x2e,0x00,
    0xd7,0x03,0x3d,0x78,0xa0,0x3a,0x34,0xf3,0x32,0xd2,0x4b,0x1f,0x97,0x38,0x89,0x01,
    0x4f,0xc2,0x8b,0x85,0xfb,0xed,0x29,0x22,0xd4,0x44,0xb5,0xda,0xbe,0x09,0x33,0xf8,
    0xf1,0x07,0x16,0xbc,0xc3,0xe7,0x25,0xae,0x64,0x74,0x7a,0xa7,0x42,0x7b,0x0c,0xdd,
    0x4f,0x81,0xf8,0x2f,0x3b,0xe4,0xb9,0x28,0xf5,0x98,0xfd,0xc6,0x03,0x05,0xec,
};

/* ---- DER 最小 TLV 解析 ----
 * 读一个元素：返回 tag，val/vlen 指向内容，pp/pl 前进到下一元素。 */
static int der_next(const u8 **pp, u32 *pl, const u8 **val, u32 *vlen) {
    const u8 *p = *pp;
    u32 left = *pl;
    if (left < 2) return -1;
    u8 tag = p[0];
    u32 len;
    p++; left--;
    if (p[0] & 0x80) {                       /* 长格式 */
        u32 nb = p[0] & 0x7f;
        p++; left--;
        if (nb == 0 || nb > 4 || nb > left) return -1;
        len = 0;
        for (u32 i = 0; i < nb; i++) len = (len << 8) | p[i];
        p += nb; left -= nb;
    } else {
        len = p[0];
        p++; left--;
    }
    if (len > left) return -1;
    *val = p; *vlen = len;
    *pp = p + len; *pl = left - len;
    return tag;
}

static int oid_is(const u8 *v, u32 n, const u8 *want, u32 wn) {
    if (n != wn) return 0;
    for (u32 i = 0; i < n; i++) if (v[i] != want[i]) return 0;
    return 1;
}

/* ---- RSA 大数（可变 limbs × u32 小端 limb，limb[0] 最低位） ----
 * 模乘用双倍加法（double-and-add）：limbs×32 轮，一次验签
 * 约 18 次模乘，握手期一次性开销可接受。 */

static int bn_ge(const u32 *a, const u32 *b, u32 limbs) {
    for (u32 i = limbs; i-- > 0; )
        if (a[i] != b[i]) return a[i] > b[i];
    return 1;   /* 相等也算 >= */
}
static void bn_sub(u32 *a, const u32 *b, u32 limbs) {   /* a -= b (a>=b) */
    u64 borrow = 0;
    for (u32 i = 0; i < limbs; i++) {
        u64 s = (u64)a[i] - b[i] - borrow;
        a[i] = (u32)s;
        borrow = (s >> 63) & 1;
    }
}
static u32 bn_dbl(u32 *a, u32 limbs) {                  /* a *= 2，返回丢弃的最高进位 */
    u32 carry = 0;
    for (u32 i = 0; i < limbs; i++) {
        u32 nc = a[i] >> 31;
        a[i] = (a[i] << 1) | carry;
        carry = nc;
    }
    return carry;
}

/* acc = (acc*2 + bit*a) mod n；acc<n、a<n 恒成立。
 * 双倍可能溢出（acc>=2^(limbs*32-1) 时）：真值 = acc + 2^(limbs*32)
 * ≡ acc - n (mod 2^(limbs*32))，回绕减 n 后再条件减一次即得真值。
 * 加法溢出（carry）时真值 = acc + 2^(limbs*32) < 2n，减 n 丢借位同理。
 * v1.44 主根因修复（bn_dbl 静默丢位）在此沿用。 */
static void bn_mstep(u32 *acc, const u32 *a, const u32 *n, u32 bit, u32 limbs) {
    u32 c = bn_dbl(acc, limbs);
    if (c) {
        bn_sub(acc, n, limbs);             /* 回绕减：借位丢弃 */
        if (bn_ge(acc, n, limbs)) bn_sub(acc, n, limbs);
    } else if (bn_ge(acc, n, limbs)) {
        bn_sub(acc, n, limbs);
    }
    if (bit) {
        u32 carry = 0;
        for (u32 i = 0; i < limbs; i++) {
            u64 s = (u64)acc[i] + a[i] + carry;
            acc[i] = (u32)s;
            carry = (u32)(s >> 32);
        }
        if (carry) {                       /* 真值 = acc+2^(limbs*32)，必 > n */
            bn_sub(acc, n, limbs);         /* 减 n 后 <n，余量表示恰为真值-n */
        }
        if (bn_ge(acc, n, limbs)) bn_sub(acc, n, limbs);
    }
}

/* out = a*b mod n（a,b < n）；t 为 limbs 个 limb 暂存，out 不得别名 a/b */
static void bn_mulmod(u32 *out, const u32 *a, const u32 *b,
                      const u32 *n, u32 *t, u32 limbs) {
    xzero((u8 *)t, limbs * 4);
    for (int i = (int)(limbs * 32) - 1; i >= 0; i--) {
        u32 bit = (b[i >> 5] >> (i & 31)) & 1;
        bn_mstep(t, a, n, bit, limbs);
    }
    xcopy((u8 *)out, (const u8 *)t, limbs * 4);
}

/* out = base^65537 mod n；tmp 需要 3×limbs 个 limb 缓冲 */
static void bn_modexp65537(u32 *out, const u32 *base, const u32 *n,
                           u32 *tmp, u32 limbs) {
    u32 *r = tmp, *t2 = tmp + limbs;          /* tmp+2*limbs 给 mulmod 暂存 */
    xzero((u8 *)r, limbs * 4);
    r[0] = 1;                                  /* r = 1 */
    /* 65537 = 1<<16 | 1：MSB 先行，17 次平方 + 2 次乘 */
    for (int i = 16; i >= 0; i--) {
        bn_mulmod(t2, r, r, n, tmp + 2 * limbs, limbs);
        xcopy((u8 *)r, (const u8 *)t2, limbs * 4);
        if (i == 16 || i == 0) {
            bn_mulmod(t2, r, base, n, tmp + 2 * limbs, limbs);
            xcopy((u8 *)r, (const u8 *)t2, limbs * 4);
        }
    }
    xcopy((u8 *)out, (const u8 *)r, limbs * 4);
}

/* 大端模数字节 → 小端 limb 数组（out 有 limbs*4 字节，先清零） */
static void bn_from_be(const u8 *be, u32 blen, u32 *out, u32 limbs) {
    xzero((u8 *)out, limbs * 4);
    for (u32 i = 0; i < blen; i++) {
        u32 idx = blen - 1 - i;                /* 从最低位字节往回 */
        out[idx >> 2] |= ((u32)be[i]) << (8 * (idx & 3));
    }
}

/* ---- PKCS#1 v1.5 验签 ----
 * sig：大端签名字节；tbs/tbs_len：待哈希原文；n_limbs：模数
 * （nlimbs 个 limb）；e：公钥指数（仅 65537）。
 * DigestInfo 前缀（RFC 8017 §9.2 注 1），v1.47 起三种哈希： */
static const u8 DI_SHA256[19] = {
    0x30,0x31,0x30,0x0d,0x06,0x09,0x60,0x86,0x48,0x01,
    0x65,0x03,0x04,0x02,0x01,0x05,0x00,0x04,0x20 };
static const u8 DI_SHA384[19] = {
    0x30,0x41,0x30,0x0d,0x06,0x09,0x60,0x86,0x48,0x01,
    0x65,0x03,0x04,0x02,0x02,0x05,0x00,0x04,0x30 };
static const u8 DI_SHA512[19] = {
    0x30,0x51,0x30,0x0d,0x06,0x09,0x60,0x86,0x48,0x01,
    0x65,0x03,0x04,0x02,0x03,0x05,0x00,0x04,0x40 };

static int rsa_pkcs1_verify(const u8 *sig, u32 sig_len,
                            const u8 *tbs, u32 tbs_len,
                            const u32 *n_limbs, u32 nlimbs, u32 e,
                            u32 hash_alg) {
    if (sig_len != nlimbs * 4 || nlimbs < 2 || nlimbs > X509_MAX_LIMBS)
        return X509_E_FORMAT;
    u32 *tmp = (u32 *)x509_alloc(5 * nlimbs * 4);   /* base/out/暂存 */
    u8  *em  = (u8 *)x509_alloc(nlimbs * 4);        /* 结果大端字节（堆，不占栈） */
    if (!tmp || !em) {
        if (tmp) x509_free(tmp);
        if (em) x509_free(em);
        return X509_E_MEM;
    }
    u32 *base = tmp, *out = tmp + nlimbs;
    for (u32 i = 0; i < nlimbs; i++) {          /* 签名大端 → 小端 limb */
        const u8 *q = sig + (nlimbs - 1 - i) * 4;
        base[i] = ((u32)q[0] << 24) | ((u32)q[1] << 16) |
                  ((u32)q[2] << 8) | (u32)q[3];
    }
    if (e == 65537u) bn_modexp65537(out, base, n_limbs, tmp + 2 * nlimbs, nlimbs);
    else { x509_free(tmp); x509_free(em); return X509_E_ALG; }
    for (u32 i = 0; i < nlimbs; i++) {          /* 结果 → 大端字节 */
        u32 v = out[nlimbs - 1 - i];
        em[i*4]   = (u8)(v >> 24); em[i*4+1] = (u8)(v >> 16);
        em[i*4+2] = (u8)(v >> 8);  em[i*4+3] = (u8)v;
    }
    x509_free(tmp);
    u32 em_len = nlimbs * 4;
    /* EM = 0x00 0x01 FF..FF 0x00 || DigestInfo || hash */
    if (em[0] != 0x00 || em[1] != 0x01) { x509_free(em); return X509_E_SIG; }
    u32 i = 2;
    while (i < em_len && em[i] == 0xFF) i++;
    if (i < 11 || i >= em_len || em[i] != 0x00) { x509_free(em); return X509_E_SIG; }
    i++;
    const u8 *di; u32 di_len, hlen;
    if (hash_alg == 384)      { di = DI_SHA384; di_len = sizeof DI_SHA384; hlen = 48; }
    else if (hash_alg == 512) { di = DI_SHA512; di_len = sizeof DI_SHA512; hlen = 64; }
    else                      { di = DI_SHA256; di_len = sizeof DI_SHA256; hlen = 32; }
    if (i + di_len + hlen != em_len) { x509_free(em); return X509_E_SIG; }
    for (u32 j = 0; j < di_len; j++)
        if (em[i + j] != di[j]) { x509_free(em); return X509_E_SIG; }
    {
        u8 h[64];
        if (hash_alg == 384)      sha384(tbs, tbs_len, h);
        else if (hash_alg == 512) sha512(tbs, tbs_len, h);
        else                      sha256(tbs, tbs_len, h);
        for (u32 j = 0; j < hlen; j++)
            if (em[i + di_len + j] != h[j]) { x509_free(em); return X509_E_SIG; }
    }
    x509_free(em);
    return X509_OK;
}

/* ---- UTCTime / GeneralizedTime → 纪元秒 ---- */
static int der_time_epoch(const u8 *v, u32 n, u64 *out) {
    u32 yy, mo, dd, hh, mi, ss;
    if (n == 13 && v[12] == 'Z') {              /* UTCTime YYMMDDHHMMSSZ */
        yy = (u32)(v[0]-'0')*10 + (v[1]-'0');
        yy = yy < 50 ? yy + 2000 : yy + 1900;
        v += 2;
    } else if (n == 15 && v[14] == 'Z') {       /* GeneralizedTime */
        yy = (u32)(v[0]-'0')*1000 + (v[1]-'0')*100 +
             (v[2]-'0')*10 + (v[3]-'0');
        v += 4;
    } else return -1;
    mo = (u32)(v[0]-'0')*10 + (v[1]-'0');
    dd = (u32)(v[2]-'0')*10 + (v[3]-'0');
    hh = (u32)(v[4]-'0')*10 + (v[5]-'0');
    mi = (u32)(v[6]-'0')*10 + (v[7]-'0');
    ss = (u32)(v[8]-'0')*10 + (v[9]-'0');
    if (mo < 1 || mo > 12 || dd < 1 || dd > 31) return -1;
    /* civil → days（Howard Hinnant days_from_civil） */
    yy -= mo <= 2;
    u64 era = (u64)yy / 400;
    u32 yoe = (u32)(yy - era * 400);
    u32 doy = (153u * (mo + (mo > 2 ? -3u : 9u)) + 2u) / 5u + dd - 1u;
    u32 doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    u64 days = era * 146097u + doe - 719468u;
    *out = days * 86400u + hh * 3600u + mi * 60u + ss;
    return 0;
}

/* ---- 证书解析：从 DER 抽出 tbs 范围、签名、有效期、SPKI 公钥 ---- */
typedef struct {
    const u8 *tbs;      u32 tbs_len;
    const u8 *sig;      u32 sig_len;   /* BIT STRING 内容（去 unused 字节） */
    u64 not_before, not_after;
    const u8 *pub_n;    u32 pub_n_len; /* SPKI 模数（大端原始字节，≤512） */
    u32 pub_e;
    const u8 *san;      u32 san_len;   /* v1.46：subjectAltName 的 GeneralNames 内容（零拷贝） */
    u32 hash_alg;                      /* v1.47：签名哈希 256/384/512（按 OID） */
} x509_cert;

static const u8 OID_SHA256RSA[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x0b};
static const u8 OID_SHA384RSA[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x0c};  /* v1.47 */
static const u8 OID_SHA512RSA[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x0d};  /* v1.47 */
static const u8 OID_RSA[]       = {0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x01};

#define PF(ret) do { X509_DBGP("x509 parse fail line %d\n", __LINE__); return (ret); } while (0)

static int x509_parse(const u8 *der, u32 len, x509_cert *c) {
    xzero((void *)c, sizeof *c);
    if (len < 2 || len > 65536) PF(X509_E_FORMAT);
    const u8 *v; u32 vl;
    const u8 *p = der; u32 left = len;
    int t = der_next(&p, &left, &v, &vl);
    if (t != 0x30) PF(X509_E_FORMAT);            /* Certificate SEQ */
    const u8 *inner = v; u32 ilen = vl;
    const u8 *tbs_hdr = inner;                   /* 签名覆盖含头的完整 tbs */
    t = der_next(&inner, &ilen, &v, &vl);
    if (t != 0x30) PF(X509_E_FORMAT);            /* tbsCertificate SEQ */
    c->tbs = tbs_hdr; c->tbs_len = (u32)(v + vl - tbs_hdr);
    t = der_next(&inner, &ilen, &v, &vl);        /* 签名算法 SEQ */
    if (t != 0x30) PF(X509_E_FORMAT);
    {
        const u8 *a = v; u32 al = vl;
        t = der_next(&a, &al, &v, &vl);
        if (t != 0x06) PF(X509_E_ALG);
        if (oid_is(v, vl, OID_SHA384RSA, sizeof OID_SHA384RSA))      c->hash_alg = 384;
        else if (oid_is(v, vl, OID_SHA512RSA, sizeof OID_SHA512RSA)) c->hash_alg = 512;
        else if (oid_is(v, vl, OID_SHA256RSA, sizeof OID_SHA256RSA)) c->hash_alg = 256;
        else PF(X509_E_ALG);
    }
    t = der_next(&inner, &ilen, &v, &vl);        /* 签名值 BIT STRING */
    if (t != 0x03 || vl < 2) PF(X509_E_FORMAT);
    c->sig = v + 1; c->sig_len = vl - 1;         /* 跳 unused-bits */
    /* ---- tbs 内部（c->tbs 含 SEQ 头，先跳过自身） ---- */
    const u8 *tp = c->tbs; u32 tl = c->tbs_len;
    t = der_next(&tp, &tl, &v, &vl);
    if (t != 0x30) PF(X509_E_FORMAT);            /* tbs SEQ 自身 */
    tp = v; tl = vl;                             /* 在 tbs 内容内解析 */
    t = der_next(&tp, &tl, &v, &vl);
    if (t == 0xA0)                               /* [0] version 可选 */
        t = der_next(&tp, &tl, &v, &vl);
    if (t != 0x02) PF(X509_E_FORMAT);            /* serialNumber */
    t = der_next(&tp, &tl, &v, &vl);
    if (t != 0x30) PF(X509_E_FORMAT);            /* signature SEQ */
    t = der_next(&tp, &tl, &v, &vl);
    if (t != 0x30) PF(X509_E_FORMAT);            /* issuer */
    t = der_next(&tp, &tl, &v, &vl);
    if (t != 0x30) PF(X509_E_FORMAT);            /* validity */
    {
        const u8 *vp = v; u32 vpl = vl;
        t = der_next(&vp, &vpl, &v, &vl);
        if (t != 0x17 && t != 0x18) PF(X509_E_FORMAT);
        if (der_time_epoch(v, vl, &c->not_before)) PF(X509_E_FORMAT);
        t = der_next(&vp, &vpl, &v, &vl);
        if (t != 0x17 && t != 0x18) PF(X509_E_FORMAT);
        if (der_time_epoch(v, vl, &c->not_after)) PF(X509_E_FORMAT);
    }
    t = der_next(&tp, &tl, &v, &vl);
    if (t != 0x30) PF(X509_E_FORMAT);            /* subject */
    t = der_next(&tp, &tl, &v, &vl);
    if (t != 0x30) PF(X509_E_FORMAT);            /* SPKI SEQ */
    {
        const u8 *sp = v; u32 spl = vl;
        t = der_next(&sp, &spl, &v, &vl);
        if (t != 0x30) PF(X509_E_FORMAT);        /* 算法 SEQ */
        {
            const u8 *a = v; u32 al = vl;
            t = der_next(&a, &al, &v, &vl);
            if (t != 0x06 || !oid_is(v, vl, OID_RSA, sizeof OID_RSA))
                PF(X509_E_ALG);
        }
        t = der_next(&sp, &spl, &v, &vl);
        if (t != 0x03 || vl < 2) PF(X509_E_FORMAT);  /* 公钥 BIT STRING */
        const u8 *kb = v + 1; u32 kbl = vl - 1;      /* 跳 unused-bits */
        t = der_next(&kb, &kbl, &v, &vl);
        if (t != 0x30) PF(X509_E_FORMAT);            /* RSA 公钥 SEQ */
        const u8 *kp = v; u32 kpl = vl;              /* 在 SEQ 内容内解析 */
        t = der_next(&kp, &kpl, &v, &vl);
        if (t != 0x02 || vl < 1 || vl > X509_MAX_LIMBS * 4 + 1) PF(X509_E_FORMAT);
        while (vl > 1 && v[0] == 0) { v++; vl--; }   /* 剥前导 0x00 */
        if (vl > X509_MAX_LIMBS * 4) PF(X509_E_FORMAT);
        c->pub_n = v; c->pub_n_len = vl;
        t = der_next(&kp, &kpl, &v, &vl);
        if (t != 0x02 || vl > 4 || vl < 1) PF(X509_E_FORMAT); /* e */
        c->pub_e = 0;
        for (u32 i = 0; i < vl; i++) c->pub_e = (c->pub_e << 8) | v[i];
    }
    /* ---- v1.46：扩展区（[3] extensions），只抽 subjectAltName ----
     * Extensions ::= SEQ OF Extension
     * Extension ::= SEQ { OID, critical BOOLEAN 可选, OCTET STRING }
     * SAN OCTET STRING 内容 = GeneralNames SEQ，逐项 GeneralName。 */
    while (tl) {
        t = der_next(&tp, &tl, &v, &vl);
        if (t < 0) PF(X509_E_FORMAT);
        if (t == 0) break;                       /* tbs 尽头 */
        if (t != 0xA3) continue;                 /* [3] extensions */
        const u8 *ep = v; u32 el = vl;
        t = der_next(&ep, &el, &v, &vl);
        if (t < 0) PF(X509_E_FORMAT);
        if (t != 0x30) continue;                 /* Extensions SEQ */
        const u8 *xp = v; u32 xl = vl;
        while (xl) {
            t = der_next(&xp, &xl, &v, &vl);
            if (t < 0) PF(X509_E_FORMAT);
            if (t == 0) break;
            if (t != 0x30) continue;             /* Extension SEQ */
            {
                const u8 *gp = v; u32 gl = vl;
                static const u8 OID_SAN[] = {0x55, 0x1D, 0x11};   /* 2.5.29.17 */
                t = der_next(&gp, &gl, &v, &vl);
                if (t != 0x06 || !oid_is(v, vl, OID_SAN, sizeof OID_SAN))
                    continue;
                t = der_next(&gp, &gl, &v, &vl); /* critical BOOLEAN 可选 */
                if (t == 0x01) t = der_next(&gp, &gl, &v, &vl);
                if (t != 0x04) continue;         /* OCTET STRING */
                const u8 *op = v; u32 ol = vl;   /* 内容 = GeneralNames SEQ */
                t = der_next(&op, &ol, &v, &vl);
                if (t != 0x30) continue;
                c->san = v; c->san_len = vl;     /* 指向 GeneralNames 内容 */
            }
        }
    }
    return X509_OK;
}
#undef PF

/* ---- TLS 1.3 Certificate 消息体迭代器 ----
 * body: [0]=rc_len + rc || 3字节列表长 || (3字节证书长 || 证书 || 2字节扩展长 || 扩展)*
 * v1.44 只取第一张；v1.45 改为迭代器逐张取，供链验证用。 */
typedef struct {
    const u8 *list; u32 list_len; u32 pos;
} cert_iter;

static int cert_iter_init(cert_iter *it, const u8 *body, u32 len) {
    if (len < 4) return X509_E_FORMAT;
    u32 rc_len = body[0];
    if (1 + rc_len + 3 > len) return X509_E_FORMAT;
    const u8 *p = body + 1 + rc_len;
    u32 left = len - 1 - rc_len;
    u32 list_len = ((u32)p[0] << 16) | ((u32)p[1] << 8) | p[2];
    p += 3; left -= 3;
    if (list_len < 3 || list_len > left) return X509_E_FORMAT;
    it->list = p; it->list_len = list_len; it->pos = 0;
    return X509_OK;
}
/* 返回 1=取到一张，0=没有更多，<0=格式错误 */
static int cert_iter_next(cert_iter *it, const u8 **der, u32 *der_len) {
    if (it->pos >= it->list_len) return 0;
    const u8 *p = it->list + it->pos;
    u32 left = it->list_len - it->pos;
    if (left < 3) return X509_E_FORMAT;
    u32 cl = ((u32)p[0] << 16) | ((u32)p[1] << 8) | p[2];
    p += 3; left -= 3;
    if (cl < 1 || cl + 2 > left) return X509_E_FORMAT;
    u32 ext_len = ((u32)p[cl] << 8) | p[cl + 1];
    if (ext_len > left - cl - 2) return X509_E_FORMAT;
    *der = p; *der_len = cl;
    it->pos += 3 + cl + 2 + ext_len;
    return 1;
}

/* 用签发者公钥（大端字节模数）验一张证书的签名 */
static int verify_with_issuer(const x509_cert *c, const x509_cert *issuer) {
    if (c->sig_len != issuer->pub_n_len) return X509_E_SIG;
    u32 limbs = (issuer->pub_n_len + 3) / 4;
    u32 *n = (u32 *)x509_alloc(limbs * 4);
    if (!n) return X509_E_MEM;
    bn_from_be(issuer->pub_n, issuer->pub_n_len, n, limbs);
    int rc = rsa_pkcs1_verify(c->sig, c->sig_len, c->tbs, c->tbs_len,
                              n, limbs, issuer->pub_e, c->hash_alg);
    x509_free(n);
    return rc;
}

/* 末张证书：对锚表逐一试验（先按签名长度过滤） */
static int verify_last_against_anchors(const x509_cert *c) {
    for (u32 i = 0; i < N_ANCHORS; i++) {
        if (anchors[i].limbs * 4 != c->sig_len) continue;
        if (rsa_pkcs1_verify(c->sig, c->sig_len, c->tbs, c->tbs_len,
                             anchors[i].n, anchors[i].limbs,
                             65537u, c->hash_alg) == X509_OK) return X509_OK;
    }
#ifdef X509_TEST_ANCHOR
    for (u32 i = 0; i < N_TEST_ANCHORS; i++) {
        if (test_anchors[i].limbs * 4 != c->sig_len) continue;
        if (rsa_pkcs1_verify(c->sig, c->sig_len, c->tbs, c->tbs_len,
                             test_anchors[i].n, test_anchors[i].limbs,
                             65537u, c->hash_alg) == X509_OK) return X509_OK;
    }
#endif
    return X509_E_SIG;
}

/* ---- v1.46：主机名核对（SAN） ----
 * 只认 dNSName（tag 0x82）；大小写不敏感；通配符只认最左整标签：
 * "*.S" 匹配 "L.S"（L 非空且不含点）。无 SAN 一律不匹配——宁严勿松。 */
static int ci_eq(u8 a, u8 b) {
    if (a >= 'A' && a <= 'Z') a += 32;
    if (b >= 'A' && b <= 'Z') b += 32;
    return a == b;
}
static int san_match(const x509_cert *c, const char *host) {
    if (!host || !host[0] || !c->san || !c->san_len) return X509_E_HOST;
    u32 hl = 0; while (host[hl]) hl++;
    if (host[hl - 1] == '.') hl--;                 /* 去结尾点 */
    if (!hl) return X509_E_HOST;
    const u8 *p = c->san; u32 l = c->san_len;
    while (l) {
        const u8 *v; u32 vl;
        int t = der_next(&p, &l, &v, &vl);
        if (t < 0) return X509_E_FORMAT;
        if (t == 0) break;
        if (t != 0x82 || vl < 1) continue;         /* 只认 dNSName */
        if (v[0] == '*') {                         /* 通配符：最左整标签 */
            if (vl < 2 || v[1] != '.') continue;   /* 得是 *.S 形态（点在后缀里） */
            u32 sl = vl - 1;                       /* ".S" 长度 */
            if (hl <= sl) continue;                /* 标签 L 得非空 */
            int dot = 0;                           /* L 里不许再有点 */
            for (u32 i = 0; i < hl - sl; i++)
                if (host[i] == '.') { dot = 1; break; }
            if (dot) continue;
            int ok = 1;
            for (u32 i = 0; i < sl; i++)
                if (!ci_eq(host[hl - sl + i], v[1 + i])) { ok = 0; break; }
            if (ok) return X509_OK;
        } else {
            if (vl != hl) continue;
            int ok = 1;
            for (u32 i = 0; i < vl; i++)
                if (!ci_eq((u8)host[i], v[i])) { ok = 0; break; }
            if (ok) return X509_OK;
        }
    }
    return X509_E_HOST;
}

/* ---- 链验证核心：证书链逐级验证 + 全链有效期 ----
 * leaf → intermediate → … → 末张逐张验签；末张对锚表验签；
 * 链上每张证书都检查有效期。 */
static int x509_verify_chain(const u8 *body, u32 body_len, u64 now) {
    cert_iter it;
    int rc = cert_iter_init(&it, body, body_len);
    if (rc) return rc;
    const u8 *der; u32 dlen;
    rc = cert_iter_next(&it, &der, &dlen);
    if (rc <= 0) return rc == 0 ? X509_E_FORMAT : rc;
    x509_cert cur;
    rc = x509_parse(der, dlen, &cur);
    if (rc) return rc;
    for (u32 depth = 0; depth < X509_MAX_CHAIN; depth++) {
        if (now && (now < cur.not_before || now > cur.not_after))
            return X509_E_EXPIRED;
        const u8 *nder; u32 ndlen;
        int has = cert_iter_next(&it, &nder, &ndlen);
        if (has < 0) return has;
        if (has == 0) return verify_last_against_anchors(&cur);
        x509_cert nxt;
        rc = x509_parse(nder, ndlen, &nxt);
        if (rc) return rc;
        rc = verify_with_issuer(&cur, &nxt);
        if (rc) return rc;
        cur = nxt;                             /* 指针都指向消息缓冲，拷贝安全 */
    }
    return X509_E_FORMAT;                      /* 链超深 */
}

/* ---- 对外 v1.46：先核对 leaf 的 SAN 主机名，再走完整链验证 ----
 * host 为 NULL/空串（IP 直连等）跳过主机名核对。 */
int x509_verify_leaf_host(const u8 *body, u32 body_len, u64 now,
                          const char *host) {
    if (host && host[0]) {
        cert_iter it;
        int rc = cert_iter_init(&it, body, body_len);
        if (rc) return rc;
        const u8 *der; u32 dlen;
        rc = cert_iter_next(&it, &der, &dlen);
        if (rc <= 0) return rc == 0 ? X509_E_FORMAT : rc;
        x509_cert leaf;
        rc = x509_parse(der, dlen, &leaf);
        if (rc) return rc;
        rc = san_match(&leaf, host);
        if (rc) return rc;
    }
    return x509_verify_chain(body, body_len, now);
}

/* 对外：只验链不核对主机名（IP 直连、自测用） */
int x509_verify_leaf(const u8 *body, u32 body_len, u64 now) {
    return x509_verify_leaf_host(body, body_len, now, 0);
}

/* ---- 自测：用内置 SWG 锚公钥验内嵌根证书自签名（真实 KAT） ---- */
int x509_selftest(void) {
    x509_cert c;
    int fails = 0;
    if (x509_parse(root_der, sizeof root_der, &c) != X509_OK) return 1;
    /* 根证书公钥必须与信任锚一致 */
    if (c.pub_n_len != 64 * 4) return 1;
    for (u32 bi = 0; bi < 64 * 4; bi++) {
        /* 大端第 bi 字节 ↔ 小端 limb：L=(255-bi)/4，块内第 (255-bi)&3 字节 */
        u8 want = (u8)((anchor_swg[(64*4 - 1 - bi) >> 2] >>
                        (8 * ((64*4 - 1 - bi) & 3))) & 0xFF);
        if (c.pub_n[bi] != want) { fails++; break; }
    }
    if (c.pub_e != 65537u) fails++;
    /* 自签名验证 = 真 RSA + 真 SHA-256 全链路 KAT */
    if (rsa_pkcs1_verify(c.sig, c.sig_len, c.tbs, c.tbs_len,
                         anchor_swg, 64, 65537u, c.hash_alg) != X509_OK) fails++;
    /* 篡改 tbs 一个字节必须验签失败 */
    {
        u8 *bad = (u8 *)x509_alloc(sizeof root_der);
        if (bad) {
            xcopy(bad, root_der, sizeof root_der);
            bad[20] ^= 0x01;                     /* 20 在 tbs 序列号区内 */
            x509_cert bc;
            int pr = x509_parse(bad, sizeof root_der, &bc);
            int vr = -99;
            if (pr == X509_OK)
                vr = rsa_pkcs1_verify(bc.sig, bc.sig_len, bc.tbs, bc.tbs_len,
                                      anchor_swg, 64, 65537u, bc.hash_alg);
            if (pr == X509_OK && vr == X509_OK) fails++;
            x509_free(bad);
        }
    }
    return fails;
}

#ifdef X509_HOST_TEST
/* 宿主机对拍：argv[1..] = 证书 DER 文件（leaf 在前，链序）。
 * -h <host> 可选：核对 leaf SAN 与 host（v1.46）。
 * 组成 TLS 1.3 Certificate 消息体后走完整链验证。 */
int main(int argc, char **argv) {
    int f = x509_selftest();
    printf("x509 selftest (root KAT + tamper): %s (%d fails)\n",
           f ? "FAIL" : "ALL PASS", f);
    if (f) return f;
    const char *host = 0;
    int first = 1;
    if (argc > 2 && argv[1][0] == '-' && argv[1][1] == 'h' && !argv[1][2]) {
        host = argv[2];
        first = 3;
    }
    if (argc > first) {
        static u8 msg[1024 * 1024];
        u32 off = 0;
        msg[off++] = 0;                                 /* request_context */
        off += 3;                                       /* 列表长度占位 */
        for (int a = first; a < argc; a++) {
            FILE *fp = fopen(argv[a], "rb");
            if (!fp) { printf("open %s failed\n", argv[a]); return 1; }
            static u8 buf[65536];
            u32 n = (u32)fread(buf, 1, sizeof buf, fp);
            fclose(fp);
            msg[off++] = (u8)(n >> 16); msg[off++] = (u8)(n >> 8); msg[off++] = (u8)n;
            xcopy(msg + off, buf, n); off += n;
            msg[off++] = 0; msg[off++] = 0;             /* 空扩展 */
        }
        {   /* 回填列表长度 */
            u32 ll = off - 4;
            msg[1] = (u8)(ll >> 16); msg[2] = (u8)(ll >> 8); msg[3] = (u8)ll;
        }
        u64 now = x509_now();
        int rc = x509_verify_leaf_host(msg, off, now, host);
        printf("chain verify (%d cert%s, host=%s): rc=%d (%s)\n", argc - first,
               argc > first + 1 ? "s" : "", host ? host : "(none)", rc,
               rc == 0 ? "TRUSTED" : rc == -3 ? "SIG MISMATCH"
             : rc == -4 ? "EXPIRED" : rc == -6 ? "HOST MISMATCH"
             : rc == -2 ? "ALG" : "FORMAT");
        return rc;
    }
    return 0;
}
#endif
