/* ============================================================
 * MiniOS v1.8 — SHA-256（FIPS 180-4）
 * 用途：root 密码只存摘要不存原文。纯计算，不碰任何设备。
 * ============================================================ */
#include "kernel.h"

static u32 K[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};

#define ROTR(x,n) (((x) >> (n)) | ((x) << (32 - (n))))

void sha256_block(u32 state[8], const u8 block[64]) {  /* v1.42: 导出给 tls13.c 增量哈希用 */
    u32 w[64];
    for (int i = 0; i < 16; i++)
        w[i] = ((u32)block[i*4] << 24) | ((u32)block[i*4+1] << 16) |
               ((u32)block[i*4+2] << 8) | (u32)block[i*4+3];
    for (int i = 16; i < 64; i++) {
        u32 s0 = ROTR(w[i-15],7) ^ ROTR(w[i-15],18) ^ (w[i-15] >> 3);
        u32 s1 = ROTR(w[i-2],17) ^ ROTR(w[i-2],19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    u32 a=state[0],b=state[1],c=state[2],d=state[3];
    u32 e=state[4],f=state[5],g=state[6],h=state[7];
    for (int i = 0; i < 64; i++) {
        u32 S1 = ROTR(e,6) ^ ROTR(e,11) ^ ROTR(e,25);
        u32 ch = (e & f) ^ (~e & g);
        u32 t1 = h + S1 + ch + K[i] + w[i];
        u32 S0 = ROTR(a,2) ^ ROTR(a,13) ^ ROTR(a,22);
        u32 maj = (a & b) ^ (a & c) ^ (b & c);
        u32 t2 = S0 + maj;
        h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    state[0]+=a; state[1]+=b; state[2]+=c; state[3]+=d;
    state[4]+=e; state[5]+=f; state[6]+=g; state[7]+=h;
}

void sha256(const u8 *data, u32 len, u8 digest[32]) {
    u32 state[8] = {
        0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
        0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19
    };
    u8 tail[128];
    u32 full = len / 64;
    for (u32 i = 0; i < full; i++)
        sha256_block(state, data + i * 64);
    u32 rem = len - full * 64;
    for (u32 i = 0; i < rem; i++) tail[i] = data[full * 64 + i];
    tail[rem] = 0x80;                        /* 补 1 */
    u32 padded = (rem + 1 <= 56) ? 64 : 128; /* 补 0 到 56 字节再长度 */
    for (u32 i = rem + 1; i < padded; i++) tail[i] = 0;
    u64 bits = (u64)len * 8;
    for (int i = 0; i < 8; i++)
        tail[padded - 1 - i] = (u8)(bits >> (8 * i));
    sha256_block(state, tail);
    if (padded == 128) sha256_block(state, tail + 64);
    for (int i = 0; i < 8; i++) {
        digest[i*4]   = (u8)(state[i] >> 24);
        digest[i*4+1] = (u8)(state[i] >> 16);
        digest[i*4+2] = (u8)(state[i] >> 8);
        digest[i*4+3] = (u8)(state[i]);
    }
}

/* ============================================================
 * v1.47 — SHA-384 / SHA-512（FIPS 180-4，同族 64 位变体）
 * 用途：x509 链验证收编 SHA-384 自签的公共根（GTS Root R1、
 * Microsoft RSA Root CA 2017）。消息长度上限 2^61 字节，
 * 这里长度只存 u64（本内核单次哈希远小于 2GB，够用）。
 * ============================================================ */
static const u64 K512[80] = {
    0x428a2f98d728ae22ULL,0x7137449123ef65cdULL,0xb5c0fbcfec4d3b2fULL,0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL,0x59f111f1b605d019ULL,0x923f82a4af194f9bULL,0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL,0x12835b0145706fbeULL,0x243185be4ee4b28cULL,0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL,0x80deb1fe3b1696b1ULL,0x9bdc06a725c71235ULL,0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL,0xefbe4786384f25e3ULL,0x0fc19dc68b8cd5b5ULL,0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL,0x4a7484aa6ea6e483ULL,0x5cb0a9dcbd41fbd4ULL,0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL,0xa831c66d2db43210ULL,0xb00327c898fb213fULL,0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL,0xd5a79147930aa725ULL,0x06ca6351e003826fULL,0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL,0x2e1b21385c26c926ULL,0x4d2c6dfc5ac42aedULL,0x53380d139d95b3dfULL,
    0x650a73548baf63deULL,0x766a0abb3c77b2a8ULL,0x81c2c92e47edaee6ULL,0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL,0xa81a664bbc423001ULL,0xc24b8b70d0f89791ULL,0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL,0xd69906245565a910ULL,0xf40e35855771202aULL,0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL,0x1e376c085141ab53ULL,0x2748774cdf8eeb99ULL,0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL,0x4ed8aa4ae3418acbULL,0x5b9cca4f7763e373ULL,0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL,0x78a5636f43172f60ULL,0x84c87814a1f0ab72ULL,0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL,0xa4506cebde82bde9ULL,0xbef9a3f7b2c67915ULL,0xc67178f2e372532bULL,
    0xca273eceea26619cULL,0xd186b8c721c0c207ULL,0xeada7dd6cde0eb1eULL,0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL,0x0a637dc5a2c898a6ULL,0x113f9804bef90daeULL,0x1b710b35131c471bULL,
    0x28db77f523047d84ULL,0x32caab7b40c72493ULL,0x3c9ebe0a15c9bebcULL,0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL,0x597f299cfc657e2aULL,0x5fcb6fab3ad6faecULL,0x6c44198c4a475817ULL
};

#define ROTR64(x,n) (((x) >> (n)) | ((x) << (64 - (n))))

static void sha512_block(u64 state[8], const u8 block[128]) {
    u64 w[80];
    for (int i = 0; i < 16; i++)
        w[i] = ((u64)block[i*8] << 56) | ((u64)block[i*8+1] << 48) |
               ((u64)block[i*8+2] << 40) | ((u64)block[i*8+3] << 32) |
               ((u64)block[i*8+4] << 24) | ((u64)block[i*8+5] << 16) |
               ((u64)block[i*8+6] << 8)  | (u64)block[i*8+7];
    for (int i = 16; i < 80; i++) {
        u64 s0 = ROTR64(w[i-15],1) ^ ROTR64(w[i-15],8) ^ (w[i-15] >> 7);
        u64 s1 = ROTR64(w[i-2],19) ^ ROTR64(w[i-2],61) ^ (w[i-2] >> 6);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    u64 a=state[0],b=state[1],c=state[2],d=state[3];
    u64 e=state[4],f=state[5],g=state[6],h=state[7];
    for (int i = 0; i < 80; i++) {
        u64 S1 = ROTR64(e,14) ^ ROTR64(e,18) ^ ROTR64(e,41);
        u64 ch = (e & f) ^ (~e & g);
        u64 t1 = h + S1 + ch + K512[i] + w[i];
        u64 S0 = ROTR64(a,28) ^ ROTR64(a,34) ^ ROTR64(a,39);
        u64 mj = (a & b) ^ (a & c) ^ (b & c);
        u64 t2 = S0 + mj;
        h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    state[0]+=a; state[1]+=b; state[2]+=c; state[3]+=d;
    state[4]+=e; state[5]+=f; state[6]+=g; state[7]+=h;
}

/* 公共主体：iv 取 SHA-384/512 各自初值，out_len 48/64 区分输出长度 */
static void sha512_core(const u8 *data, u32 len, u8 *digest, u32 out_len,
                        const u64 iv[8]) {
    u64 state[8];
    for (int i = 0; i < 8; i++) state[i] = iv[i];
    u8 tail[256];
    u32 full = len / 128;                        /* SHA-512 块长 128 字节 */
    for (u32 i = 0; i < full; i++)
        sha512_block(state, data + i * 128);
    u32 rem = len - full * 128;
    for (u32 i = 0; i < rem; i++) tail[i] = data[full * 128 + i];
    tail[rem] = 0x80;
    /* 512 位长度字段：补 0 使 (rem+1+16) 对齐 128 字节块 */
    u32 padded = (rem + 1 <= 112) ? 128 : 256;
    for (u32 i = rem + 1; i < padded; i++) tail[i] = 0;
    u64 bits = (u64)len * 8;                     /* 高 64 位恒 0（len < 2^61） */
    for (int i = 0; i < 8; i++)
        tail[padded - 1 - i] = (u8)(bits >> (8 * i));
    sha512_block(state, tail);
    if (padded == 256) sha512_block(state, tail + 128);
    for (u32 i = 0; i < out_len / 8; i++) {
        u64 v = state[i];
        digest[i*8]   = (u8)(v >> 56); digest[i*8+1] = (u8)(v >> 48);
        digest[i*8+2] = (u8)(v >> 40); digest[i*8+3] = (u8)(v >> 32);
        digest[i*8+4] = (u8)(v >> 24); digest[i*8+5] = (u8)(v >> 16);
        digest[i*8+6] = (u8)(v >> 8);  digest[i*8+7] = (u8)v;
    }
}

static const u64 IV384[8] = {
    0xcbbb9d5dc1059ed8ULL,0x629a292a367cd507ULL,0x9159015a3070dd17ULL,0x152fecd8f70e5939ULL,
    0x67332667ffc00b31ULL,0x8eb44a8768581511ULL,0xdb0c2e0d64f98fa7ULL,0x47b5481dbefa4fa4ULL
};
static const u64 IV512[8] = {
    0x6a09e667f3bcc908ULL,0xbb67ae8584caa73bULL,0x3c6ef372fe94f82bULL,0xa54ff53a5f1d36f1ULL,
    0x510e527fade682d1ULL,0x9b05688c2b3e6c1fULL,0x1f83d9abfb41bd6bULL,0x5be0cd19137e2179ULL
};

void sha384(const u8 *data, u32 len, u8 digest[48]) {
    sha512_core(data, len, digest, 48, IV384);
}
void sha512(const u8 *data, u32 len, u8 digest[64]) {
    sha512_core(data, len, digest, 64, IV512);
}
