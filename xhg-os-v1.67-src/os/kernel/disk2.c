/* ============================================================
 * MiniOS v1.1 — 第二块硬盘（主通道从盘）
 * 和第一块盘同一个 ATA 通道，靠 0x1F6 的 drive 位区分。
 * 布局照抄第一块盘：LBA 63 起目录（32 条目 x 20 字节），
 * 文件数据从 LBA 96 开始，每文件 128 扇区（64KB）。
 * 命令：ls2 看目录，put2 内存盘→第二块盘，get2 反向取回。
 * ============================================================ */
#include "kernel.h"

#define DIR_LBA    63
#define DIR_SECT   2
#define FILE_LBA   96
#define FILE_SECT  128
#define DIRENT_LEN 20
#define DIRENT_MAX 32

static u8 dirbuf[DIR_SECT * 512];

/* v1.42：文件搬运缓冲改为与 shell 的 save/load 共享（fs_io_buf）。
 * 两边都是 128 扇区（64KB）的同构缓冲，且都只在 shell 命令里同步使用，
 * 不会并发——合并后内核 BSS 净省 64KB（v1.42 链接已顶到 0xA0000 上限）。 */
/* v1.47：搬到内核堆（BSS 顶到 0xA0000，给 SHA-384/512 锚点腾地方） */
u8 *fs_io_buf;
void fs_io_buf_init(void) { fs_io_buf = kmalloc(FILE_SECT * 512); }
#define filebuf fs_io_buf

static void put_u32(u8 *p, u32 v) {
    p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24;
}
static u32 get_u32(const u8 *p) {
    return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static int str_eq2(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

void disk2_ls(void) {
    if (ata2_read_sectors(DIR_LBA, DIR_SECT, dirbuf)) {
        printf("ls2: disk error (2nd drive missing?)\n");
        return;
    }
    int any = 0;
    for (int i = 0; i < DIRENT_MAX; i++) {
        const u8 *e = dirbuf + i * DIRENT_LEN;
        if (!e[0]) continue;
        any = 1;
        printf("  %s  (%d B)\n", (const char *)e, get_u32(e + 12));
    }
    if (!any) printf("  (2nd disk empty)\n");
}

/* 内存盘 → 第二块盘。0 成功 */
int disk2_put(const char *name) {
    const char *data = fs_read(name);
    if (!data) return -1;
    u32 n = 0;
    while (data[n]) n++;
    if (n > FILE_SECT * 512 - 1) return -2;      /* 超 64KB */
    if (ata2_read_sectors(DIR_LBA, DIR_SECT, dirbuf)) return -3;
    int match = -1, empty = -1;
    for (int i = 0; i < DIRENT_MAX; i++) {
        const u8 *e = dirbuf + i * DIRENT_LEN;
        if (str_eq2((const char *)e, name)) { match = i; break; }
        if (e[0] == 0 && empty < 0) empty = i;
    }
    int slot = match >= 0 ? match : empty;
    if (slot < 0) return -4;                     /* 目录满 */
    for (u32 i = 0; i <= n; i++) filebuf[i] = data[i];
    for (u32 i = n + 1; i < FILE_SECT * 512; i++) filebuf[i] = 0;
    u32 lba = FILE_LBA + (u32)slot * FILE_SECT;
    if (ata2_write_sectors(lba, FILE_SECT, filebuf)) return -3;
    u8 *e = dirbuf + slot * DIRENT_LEN;
    int k = 0;
    for (; k < 11 && name[k]; k++) e[k] = name[k];
    e[k] = 0;
    put_u32(e + 12, n);
    put_u32(e + 16, lba);
    if (ata2_write_sectors(DIR_LBA, DIR_SECT, dirbuf)) return -3;
    return 0;
}

/* 第二块盘 → 内存盘。0 成功 */
int disk2_get(const char *name) {
    if (ata2_read_sectors(DIR_LBA, DIR_SECT, dirbuf)) return -3;
    for (int i = 0; i < DIRENT_MAX; i++) {
        u8 *e = dirbuf + i * DIRENT_LEN;
        if (e[0] && str_eq2((const char *)e, name)) {
            u32 size = get_u32(e + 12);
            u32 lba = get_u32(e + 16);
            if (ata2_read_sectors(lba, FILE_SECT, filebuf)) return -3;
            filebuf[size] = 0;
            return fs_write(name, (const char *)filebuf);
        }
    }
    return -1;                                   /* 没这个文件 */
}
