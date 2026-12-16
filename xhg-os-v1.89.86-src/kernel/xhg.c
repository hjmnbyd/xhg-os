/* ============================================================
 * MiniOS v1.34 — XHG 接入：内核指纹封印 + 文件指纹
 * ① 开机防篡改：构建时用 XHG Turbo X 哈希给内核只读区算一份
 *    指纹，封存在磁盘 LBA 390（v1.35 挪到 350；v1.45 内核长过 178176
 *    字节后 350 又落进内核镜像自身——挪到 390，仍在 app3（400）前）。
 *    开机 POST 第 11 项现场重算指纹对暗号——盘上内核被人动过
 *    一个字节，指纹就对不上，红灯 + 嘀一声。
 * ② xhgsum 命令：给 MFS 里的文件算 XHG 指纹（自研哈希第一次
 *    在 MiniOS 里干活）。
 * ============================================================ */
#include "kernel.h"
#include "xhg.h"

/* 封印扇区布局：魔数 8 字节 + 只读区长度 u32 + 保留 u32 + 指纹 32 字节 */
/* v1.56：内核长过 200704 字节（0x38A00 起），390 落进内核镜像自身——
 * 挪到 396：内核尾（LBA 394）之后、app3（400）之前。 */
#define XHG_SEAL_LBA   452    /* v1.89.77：内核 226040B（tz 模块）尾 LBA 450，封印从 444 挪来
                               * （装载段补到 LBA 451、账本 453、app3 480 之前） */
static const char XHG_SEAL_MAGIC[8] = { 'X','H','G','S','E','A','L','1' };

/* 读封印。返回 0=读到，-1=盘上没有封印（或魔数不对） */
int xhg_seal_read(u32 *ro_end_off, u8 digest[32]) {
    static u8 sec[512];
    if (ata_read_sectors(XHG_SEAL_LBA, 1, sec) != 0) return -1;
    for (int i = 0; i < 8; i++)
        if (sec[i] != (u8)XHG_SEAL_MAGIC[i]) return -1;
    u32 off = (u32)sec[8] | ((u32)sec[9] << 8) | ((u32)sec[10] << 16) | ((u32)sec[11] << 24);
    if (off == 0 || off > 1024 * 1024) return -1;      /* 长度离谱 = 封印坏 */
    for (int i = 0; i < 32; i++) digest[i] = sec[16 + i];
    *ro_end_off = off;
    return 0;
}

/* 现场重算内核只读区（v1.71 起链接在 0x4000000，ro_end_off 字节）的 XHG 指纹 */
void xhg_kernel_digest(u32 ro_end_off, u8 out[32]) {
    xhgtx_buf((const void *)0x4000000UL, ro_end_off, out);
}

/* 给 MFS 文件算 XHG 指纹。0=成功，-1=文件不存在，-2=读失败 */
int xhg_hash_file(const char *path, u8 out[32]) {
    int ino = mfs_vfs_lookup(path);
    if (ino < 0) return -1;
    int size = mfs_vsize(ino);
    if (size < 0) return -1;
    xhgtx_t c;
    xhgtx_init(&c);
    static u8 chunk[4096];
    u32 done = 0;
    while (done < (u32)size) {
        u32 n = (u32)size - done;
        if (n > sizeof(chunk)) n = sizeof(chunk);
        if (mfs_vread(ino, done, chunk, n) != (int)n) return -2;
        xhgtx_update(&c, chunk, n);
        done += n;
    }
    xhgtx_final(&c, out);
    return 0;
}
