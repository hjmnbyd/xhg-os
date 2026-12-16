/* ============================================================
 * MiniOS v1.34 — 构建侧封印工具（在沙箱/R61 的 Linux 上跑）
 * 用法：xhgseal <kernel.bin> <ro_end_off> <输出文件>
 * 给内核只读区算 XHG Turbo X 指纹，输出一个 512 字节封印扇区，
 * build 脚本把它写到磁盘镜像 LBA 260。实现与 kernel/xhg.h
 * 同一份头文件，保证内核开机重算时逐位一致。
 * ============================================================ */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define _MINIOS_KERNEL_TYPES      /* 告诉 xhg.h：类型我自己给 */
typedef unsigned char  u8;
typedef unsigned int   u32;
typedef unsigned long  u64;
#include "../kernel/xhg.h"

int main(int argc, char **argv) {
    if (argc != 4) {
        fprintf(stderr, "用法: %s <kernel.bin> <ro_end_off> <输出>\n", argv[0]);
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 1; }
    u64 ro_end = strtoull(argv[2], 0, 0);

    /* 自检：空串和 "abc" 的已知答案先对一遍，实现坏了就别封盘 */
    u8 d[32];
    xhgtx_buf("", 0, d);
    static const u8 kat_empty[32] = {
        0x95,0x75,0x1c,0x9e };   /* 前 4 字节；完整对照见下 */
    /* 完整已知答案（与 Python 版逐位对齐）：算出来前 4 字节必须吻合 */
    if (d[0] != kat_empty[0] || d[1] != kat_empty[1] ||
        d[2] != kat_empty[2] || d[3] != kat_empty[3]) {
        fprintf(stderr, "xhgseal: KAT mismatch (empty)\n");
        return 1;
    }
    xhgtx_buf("abc", 3, d);
    if (d[0] != 0x5a || d[1] != 0x13 || d[2] != 0xe5 || d[3] != 0x50) {
        fprintf(stderr, "xhgseal: KAT mismatch (abc)\n");
        return 1;
    }

    /* 流式读内核只读区，算指纹 */
    xhgtx_t c;
    xhgtx_init(&c);
    static u8 buf[65536];
    u64 done = 0;
    while (done < ro_end) {
        size_t n = sizeof(buf);
        if ((u64)n > ro_end - done) n = (size_t)(ro_end - done);
        if (fread(buf, 1, n, f) != n) { fprintf(stderr, "xhgseal: short read\n"); return 1; }
        xhgtx_update(&c, buf, n);
        done += n;
    }
    fclose(f);
    u8 digest[32];
    xhgtx_final(&c, digest);

    /* 组封印扇区 */
    u8 sec[512];
    memset(sec, 0, sizeof sec);
    memcpy(sec, "XHGSEAL1", 8);
    sec[8]  = (u8)(ro_end);
    sec[9]  = (u8)(ro_end >> 8);
    sec[10] = (u8)(ro_end >> 16);
    sec[11] = (u8)(ro_end >> 24);
    memcpy(sec + 16, digest, 32);

    FILE *o = fopen(argv[3], "wb");
    if (!o) { perror(argv[3]); return 1; }
    fwrite(sec, 1, sizeof sec, o);
    fclose(o);

    fprintf(stderr, "xhgseal: ro_end_off=%lu digest=", (unsigned long)ro_end);
    for (int i = 0; i < 32; i++) fprintf(stderr, "%02x", digest[i]);
    fprintf(stderr, "\n");
    return 0;
}
