/* ============================================================
 * XHG OS v1.79 — ffstore：disk3（副通道主盘）火狐文件仓
 * 官方 firefox-bin + GTK 栈全是远超 MFS 上限的大文件，
 * 单独一块 512MB 盘做「表 + 连续扇区段」的扁平仓：
 *   LBA 0        魔数 "XHGFFS3" + 条目数
 *   LBA 1..17    条目表（128 条 × 72 字节）：名字/LBA/扇区数/大小
 *   LBA 64 起    文件数据（连续扇区，由打包工具 ff_pack.py 写好）
 * 内核只读；写镜像在宿主侧完成。
 * /ffx/ 前缀的路径按表里的相对名（如 lib/libgtk-3.so.0）查找。
 * ============================================================ */
#include "kernel.h"

#define FF_MAGIC0 'X'
#define FF_LBA_TAB  0        /* 表头扇区 */
#define FF_LBA_ENT  1        /* 条目表起始扇区 */
#define FF_NENT     128
#define FF_ENT_SEC  18       /* 条目表占 18 扇区（128*72=9216B） */
#define FF_LBA_DATA 64       /* 数据区起始 */

/* struct ff_ent 定义在 kernel.h（vfs.c 也要用） */

static struct ff_ent ff_tab[FF_NENT];
static int ff_loaded = 0;
static int ff_count = 0;

/* 首次访问时把整张表读进内存（18 扇区 = 9KB 静态缓冲） */
static int ff_load_tab(void) {
    if (ff_loaded) return 0;
    static u8 buf[FF_ENT_SEC * 512];
    if (ata3_read_sectors(FF_LBA_TAB, 1, buf)) return -1;
    if (buf[0] != FF_MAGIC0 || buf[1] != 'H' || buf[2] != 'G' || buf[3] != 'F')
        return -1;                       /* 没插火狐仓盘或镜像没打包 */
    u32 n = *(u32 *)(buf + 4);
    if (n > FF_NENT) n = FF_NENT;
    ff_count = (int)n;
    if (ata3_read_sectors(FF_LBA_ENT, FF_ENT_SEC, (u8 *)ff_tab)) return -1;
    ff_loaded = 1;
    return 0;
}

/* /ffx/xxx → 表内条目；找不到返回 0（安全哨兵，同 rawfile_lba 约定） */
struct ff_ent *ffstore_lookup(const char *path) {
    /* 前缀必须是 /ffx/ */
    if (path[0] != '/' || path[1] != 'f' || path[2] != 'f' || path[3] != 'x' ||
        path[4] != '/')
        return 0;
    if (ff_load_tab()) return 0;
    const char *rel = path + 5;
    for (int i = 0; i < ff_count; i++) {
        if (!ff_tab[i].name[0]) continue;
        const char *a = rel;
        const char *b = ff_tab[i].name;
        while (*a && *a == *b) { a++; b++; }
        if (*a == 0 && *b == 0) return &ff_tab[i];
    }
    return 0;
}

/* ffstore 读：从条目数据区第 off 字节读 n 字节（弹跳缓冲中转）
 * v1.81：弹跳缓冲扩到 64KB（128 扇区），配合 ata3 多扇区命令——
 * libxul 157MB 全靠这条路读进来，16 扇区粒度太碎。 */
long ffstore_read(u32 lba, u64 off, u8 *dst, u32 n) {
    static u8 bounce[128 * 512];
    u32 done = 0;
    while (done < n) {
        u32 sec = lba + (u32)((off + done) / 512);
        u32 skip = (u32)((off + done) & 511);
        u32 nsec = 128;
        if ((u64)skip + (n - done) < (u64)nsec * 512)
            nsec = (u32)((skip + (n - done) + 511) / 512);
        if (ata3_read_sectors(sec, nsec, bounce)) return -5;
        u32 chunk = nsec * 512 - skip;
        if (chunk > n - done) chunk = n - done;
        for (u32 k = 0; k < chunk; k++) dst[done + k] = bounce[skip + k];
        done += chunk;
    }
    return (long)done;
}
