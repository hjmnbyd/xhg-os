/* ============================================================
 * MiniOS v1.15 — MFS 磁盘文件系统
 * 第一个真正的文件系统：数据落盘，关机重启还在。
 * 之前的 fs.c 是内存盘（关机就没），disk2.c 只会整文件搬运；
 * MFS 有超级块、块位图、inode 表和目录树。
 * v1.71：整体搬到第二块盘（主通道从盘，32MB 专盘专用），
 * 第一块盘让给引导/内核/程序区，互不干扰；容量 4MB→约31.5MB、
 * inode 64→512，给 Python 标准库腾地方。
 *
 * 布局（第二块盘）：
 *   LBA 2048        超级块（1 扇区）
 *   LBA 2049~2064   块位图（63000 个数据块 → 7.7KB → 16 扇区）
 *   LBA 2065~2128   inode 表（512 个 × 64B = 32KB → 64 扇区）
 *   LBA 2129 起     数据区（63000 块 × 512B ≈ 31.5MB）
 *
 * inode：64 字节，11 个直接块 + 1 个一级间接块 + 1 个二级间接块
 * （v1.50，记录仍是 64B，dindirect 用的是原来空着的 56~59 字节，
 * 老盘上那里是 0 = 没用，天然兼容），单文件上限
 * 11*512 + 128*512 + 128*128*512 ≈ 8.4MB；代码里按 MFS_MAXFILE 设限
 * （v1.71 收到 16000 块 ≈ 7.8MB，给别的文件留地方）。
 * 目录也是文件：内容是一串 32 字节目录项 {inode 号, 名字}，
 * 根目录固定是 0 号 inode。
 * ============================================================ */
#include "kernel.h"

/* ---- 磁盘布局 ---- */
#define MFS_LBA        2048
#define MFS_BLOCKS     63000             /* 数据块总数（约 31.5MB） */
#define MFS_INODES     512
#define SB_LBA         (MFS_LBA)         /* 超级块 */
#define BM_LBA         (MFS_LBA + 1)     /* 位图，16 扇区 */
#define INO_LBA        (MFS_LBA + 17)    /* inode 表，64 扇区 */
#define DATA_LBA       (MFS_LBA + 81)    /* 数据区起点 */

#define MAGIC          0x3153464Du       /* "MFS1" 小端 */

#define T_FILE 1
#define T_DIR  2

struct mfs_super {
    u32 magic;
    u32 total_blocks;
    u32 total_inodes;
    u32 bitmap_lba;
    u32 inode_lba;
    u32 data_lba;
    u32 root_inode;
};

struct mfs_inode {
    u32 size;
    u8  type;
    u32 direct[11];
    u32 indirect;                        /* 一级间接块号，0 = 没用 */
    u32 dindirect;                       /* v1.50：二级间接块号，0 = 没用 */
};

/* v1.50：单文件上限。理论 8.4MB，但数据区总共 31.5MB 还要别的文件住，
 * 收到 16000 块（7.8MB）够 libc.so.6（2.1MB）这类真家伙落脚还有富余 */
#define MFS_MAXFILE  (16000u * 512)

#define DIRENT_LEN  32
#define NAME_MAX    27

/* ---- 静态缓冲（内核堆只有 64KB，别去挤） ---- */
static u8  bm_cache[8000];               /* 位图缓存：63000 块 = 7875B，取整 8000 */
static u8  iobuf[512];                   /* 数据块中转 */
static u8  indbuf[512];                  /* 一级间接块中转 */
static u8  dinbuf[512];                  /* v1.50：二级间接顶层表中转 */
static u8  din2buf[512];                 /* v1.50：二级间接第二层表中转 */

static int bm_dirty;

/* ---- 小工具 ---- */
static void put_u32(u8 *p, u32 v) {
    p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24;
}
static u32 get_u32(const u8 *p) {
    return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}
static int s_eq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static int s_len(const char *s) { int n = 0; while (s[n]) n++; return n; }

/* ---- inode 读写（整表在盘上，按 64B 一条取） ---- */
static int inode_read(u32 no, struct mfs_inode *out) {
    if (no >= MFS_INODES) return -1;
    u8 sec[512];
    u32 lba = INO_LBA + no / 8;          /* 每扇区 8 条 inode */
    if (ata2_read_sectors(lba, 1, sec)) return -1;
    const u8 *p = sec + (no % 8) * 64;
    out->size = get_u32(p);
    out->type = p[4];
    for (int i = 0; i < 11; i++) out->direct[i] = get_u32(p + 8 + i * 4);
    out->indirect = get_u32(p + 52);
    out->dindirect = get_u32(p + 56);    /* v1.50：老盘上是 0，天然兼容 */
    return 0;
}

static int inode_write(u32 no, const struct mfs_inode *in) {
    if (no >= MFS_INODES) return -1;
    u32 lba = INO_LBA + no / 8;
    u8 sec[512];
    if (ata2_read_sectors(lba, 1, sec)) return -1;   /* 同扇区别的 inode 别丢 */
    u8 *p = sec + (no % 8) * 64;
    put_u32(p, in->size);
    p[4] = in->type;
    for (int i = 5; i < 8; i++) p[i] = 0;           /* 填充对齐 */
    for (int i = 0; i < 11; i++) put_u32(p + 8 + i * 4, in->direct[i]);
    put_u32(p + 52, in->indirect);
    put_u32(p + 56, in->dindirect);      /* v1.50 */
    for (int i = 60; i < 64; i++) p[i] = 0;
    return ata2_write_sectors(lba, 1, sec);
}

/* ---- 位图：分配 / 释放 ---- */
static void bm_flush(void) {
    if (bm_dirty) { ata2_write_sectors(BM_LBA, 16, bm_cache); bm_dirty = 0; }
}

static int block_alloc(void) {
    /* 从 1 号块开始：0 号永久保留——0 在块号里当「未分配」哨兵用 */
    for (u32 i = 1; i < MFS_BLOCKS; i++) {
        if (!(bm_cache[i >> 3] & (1 << (i & 7)))) {
            bm_cache[i >> 3] |= (u8)(1 << (i & 7));
            bm_dirty = 1;
            return (int)i;
        }
    }
    return -1;                           /* 盘满了 */
}

static void block_free(u32 b) {
    if (b >= MFS_BLOCKS) return;
    bm_cache[b >> 3] &= (u8)~(1 << (b & 7));
    bm_dirty = 1;
}

/* ---- 文件第 n 块的物理块号（0 = 还没分配） ---- */
static u32 file_block_no(const struct mfs_inode *in, u32 n) {
    if (n < 11) return in->direct[n];
    u32 i = n - 11;
    if (i < 128) {                       /* 一级间接 */
        if (!in->indirect) return 0;
        if (ata2_read_sectors(DATA_LBA + in->indirect, 1, indbuf)) return 0;
        return get_u32(indbuf + i * 4);
    }
    /* v1.50：二级间接（n >= 139） */
    u32 d = i - 128;
    if (d >= 128u * 128 || !in->dindirect) return 0;
    if (ata2_read_sectors(DATA_LBA + in->dindirect, 1, dinbuf)) return 0;
    u32 t2 = get_u32(dinbuf + (d / 128) * 4);
    if (!t2) return 0;
    if (ata2_read_sectors(DATA_LBA + t2, 1, din2buf)) return 0;
    return get_u32(din2buf + (d % 128) * 4);
}

/* 给文件第 n 块分配物理块并登记（间接块按需建） */
static int file_block_set(struct mfs_inode *in, u32 n, u32 phys) {
    if (n < 11) {
        in->direct[n] = phys;
        return 0;
    }
    u32 i = n - 11;
    if (i < 128) {                       /* 一级间接 */
        if (!in->indirect) {
            int b = block_alloc();
            if (b < 0) return -1;
            for (int k = 0; k < 512; k++) indbuf[k] = 0;
            if (ata2_write_sectors(DATA_LBA + b, 1, indbuf)) return -1;
            in->indirect = (u32)b;
        }
        if (ata2_read_sectors(DATA_LBA + in->indirect, 1, indbuf)) return -1;
        put_u32(indbuf + i * 4, phys);
        return ata2_write_sectors(DATA_LBA + in->indirect, 1, indbuf);
    }
    /* v1.50：二级间接（n >= 139） */
    u32 d = i - 128;
    if (d >= 128u * 128) return -1;      /* 超 MFS_MAXFILE */
    if (!in->dindirect) {
        int b = block_alloc();
        if (b < 0) return -1;
        for (int k = 0; k < 512; k++) dinbuf[k] = 0;
        if (ata2_write_sectors(DATA_LBA + b, 1, dinbuf)) return -1;
        in->dindirect = (u32)b;
    }
    if (ata2_read_sectors(DATA_LBA + in->dindirect, 1, dinbuf)) return -1;
    u32 t2 = get_u32(dinbuf + (d / 128) * 4);
    if (!t2) {                           /* 第二层表按需建 */
        int b = block_alloc();
        if (b < 0) return -1;
        for (int k = 0; k < 512; k++) din2buf[k] = 0;
        if (ata2_write_sectors(DATA_LBA + b, 1, din2buf)) return -1;
        t2 = (u32)b;
        put_u32(dinbuf + (d / 128) * 4, t2);
        if (ata2_write_sectors(DATA_LBA + in->dindirect, 1, dinbuf)) return -1;
    }
    if (ata2_read_sectors(DATA_LBA + t2, 1, din2buf)) return -1;
    put_u32(din2buf + (d % 128) * 4, phys);
    return ata2_write_sectors(DATA_LBA + t2, 1, din2buf);
}

/* 释放文件占的所有数据块（含两级间接块本身） */
static void file_free_blocks(struct mfs_inode *in) {
    for (int i = 0; i < 11; i++)
        if (in->direct[i]) { block_free(in->direct[i]); in->direct[i] = 0; }
    if (in->indirect) {
        if (ata2_read_sectors(DATA_LBA + in->indirect, 1, indbuf) == 0)
            for (u32 k = 0; k < 128; k++) {
                u32 b = get_u32(indbuf + k * 4);
                if (b) block_free(b);
            }
        block_free(in->indirect);
        in->indirect = 0;
    }
    if (in->dindirect) {                 /* v1.50：二级间接整棵树 */
        if (ata2_read_sectors(DATA_LBA + in->dindirect, 1, dinbuf) == 0)
            for (u32 t = 0; t < 128; t++) {
                u32 t2 = get_u32(dinbuf + t * 4);
                if (!t2) continue;
                if (ata2_read_sectors(DATA_LBA + t2, 1, din2buf) == 0)
                    for (u32 k = 0; k < 128; k++) {
                        u32 b = get_u32(din2buf + k * 4);
                        if (b) block_free(b);
                    }
                block_free(t2);
            }
        block_free(in->dindirect);
        in->dindirect = 0;
    }
    in->size = 0;
}

/* ---- 路径解析 ----
 * walk(path)          → 返回 inode 号（不存在返回 -1）
 * parent_of(path, out)→ 拆出父目录 inode 号 + 最后一级名字
 */
static int walk(const char *path) {
    if (!path || !path[0]) return -1;
    char clean[128];
    if (path[0] != '/') {                /* 裸文件名按根下处理 */
        clean[0] = '/';
        int cn = 1;
        for (int i = 0; path[i] && cn < 127; i++) clean[cn++] = path[i];
        clean[cn] = 0;
        path = clean;
    }
    u32 cur = 0;                         /* 根目录 */
    char name[NAME_MAX + 2];
    const char *p = path;
    while (*p == '/') p++;
    while (*p) {
        int n = 0;
        while (*p && *p != '/') {
            if (n <= NAME_MAX) name[n] = *p;
            n++; p++;
        }
        if (n > NAME_MAX) return -1;
        name[n] = 0;
        /* 在当前目录里找 name */
        struct mfs_inode din;
        if (inode_read(cur, &din)) return -1;
        if (din.type != T_DIR) return -1;
        int found = -1;
        u32 blocks = (din.size + 511) / 512;
        for (u32 b = 0; b < blocks && found < 0; b++) {
            u32 phys = file_block_no(&din, b);
            if (!phys) break;
            if (ata2_read_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
            for (u32 off = 0; off < 512; off += DIRENT_LEN) {
                u32 ino = get_u32(iobuf + off);
                if (ino && s_eq((const char *)(iobuf + off + 4), name)) {
                    found = (int)ino; break;
                }
            }
        }
        if (found < 0) return -1;
        cur = (u32)found;
        while (*p == '/') p++;
    }
    return (int)cur;
}

static int parent_of(const char *path, u32 *parent, char *out_name) {
    if (!path || !path[0]) return -1;
    /* 去掉尾部多余的 /；裸文件名按根下处理（与 wget 行为一致） */
    char clean[128];
    int n = 0;
    if (path[0] != '/') clean[n++] = '/';
    for (int i = 0; path[i] && n < 127; i++) clean[n++] = path[i];
    clean[n] = 0;
    while (n > 1 && clean[n - 1] == '/') clean[--n] = 0;
    /* 找最后一个 / */
    int slash = -1;
    for (int i = 0; clean[i]; i++) if (clean[i] == '/') slash = i;
    if (slash < 0) return -1;
    const char *base = clean + slash + 1;
    if (!*base) return -1;               /* 路径以 / 结尾 */
    if (s_len(base) > NAME_MAX) return -1;
    int j = 0;
    for (; base[j]; j++) out_name[j] = base[j];
    out_name[j] = 0;
    if (slash == 0) { *parent = 0; return 0; }   /* 就在根下 */
    clean[slash] = 0;
    int pi = walk(clean);
    if (pi < 0) return -1;
    *parent = (u32)pi;
    return 0;
}

/* 在目录里加一条目录项（目录文件按需扩块） */
static int dir_add(u32 dir, const char *name, u32 ino) {
    struct mfs_inode din;
    if (inode_read(dir, &din) || din.type != T_DIR) return -1;
    u32 blocks = (din.size + 511) / 512;
    /* 先找现成空位 */
    for (u32 b = 0; b < blocks; b++) {
        u32 phys = file_block_no(&din, b);
        if (!phys) break;
        if (ata2_read_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
        for (u32 off = 0; off < 512; off += DIRENT_LEN) {
            if (!get_u32(iobuf + off)) {
                put_u32(iobuf + off, ino);
                for (int k = 0; k < NAME_MAX + 1; k++) iobuf[off + 4 + k] = 0;
                for (int k = 0; name[k]; k++) iobuf[off + 4 + k] = name[k];
                return ata2_write_sectors(DATA_LBA + phys, 1, iobuf);
            }
        }
    }
    /* 没空位：目录文件末尾扩一块 */
    if (din.size % 512 == 0 || blocks == 0) {
        int nb = block_alloc();
        if (nb < 0) return -1;
        for (int k = 0; k < 512; k++) iobuf[k] = 0;
        put_u32(iobuf, ino);
        for (int k = 0; name[k]; k++) iobuf[4 + k] = name[k];
        if (file_block_set(&din, blocks, (u32)nb)) { block_free((u32)nb); return -1; }
        din.size += DIRENT_LEN;
        if (inode_write(dir, &din)) return -1;
        return ata2_write_sectors(DATA_LBA + nb, 1, iobuf);
    }
    /* 最后一块还有半截空间：写进最后一块的尾部 */
    u32 phys = file_block_no(&din, blocks - 1);
    if (!phys) return -1;
    if (ata2_read_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
    u32 off = din.size % 512;
    put_u32(iobuf + off, ino);
    for (int k = 0; k < NAME_MAX + 1; k++) iobuf[off + 4 + k] = 0;
    for (int k = 0; name[k]; k++) iobuf[off + 4 + k] = name[k];
    din.size += DIRENT_LEN;
    if (inode_write(dir, &din)) return -1;
    return ata2_write_sectors(DATA_LBA + phys, 1, iobuf);
}

/* ---- 对外接口 ---- */

int mfs_format(void) {
    struct mfs_super sb;
    sb.magic = MAGIC;
    sb.total_blocks = MFS_BLOCKS;
    sb.total_inodes = MFS_INODES;
    sb.bitmap_lba = BM_LBA;
    sb.inode_lba = INO_LBA;
    sb.data_lba = DATA_LBA;
    sb.root_inode = 0;
    u8 sec[512];
    for (int i = 0; i < 512; i++) sec[i] = 0;
    put_u32(sec, sb.magic);
    put_u32(sec + 4, sb.total_blocks);
    put_u32(sec + 8, sb.total_inodes);
    put_u32(sec + 12, sb.bitmap_lba);
    put_u32(sec + 16, sb.inode_lba);
    put_u32(sec + 20, sb.data_lba);
    put_u32(sec + 24, sb.root_inode);
    if (ata2_write_sectors(SB_LBA, 1, sec)) return -1;

    for (int i = 0; i < 8000; i++) bm_cache[i] = 0;
    bm_dirty = 1;
    bm_flush();

    for (int i = 0; i < 64; i++) {
        for (int k = 0; k < 512; k++) sec[k] = 0;
        if (ata2_write_sectors(INO_LBA + i, 1, sec)) return -1;
    }
    /* 0 号 = 根目录 */
    struct mfs_inode root;
    root.size = 0; root.type = T_DIR; root.indirect = 0;
    for (int i = 0; i < 11; i++) root.direct[i] = 0;
    return inode_write(0, &root);
}

void mfs_init(void) {
    u8 sec[512];
    for (int i = 0; i < 8000; i++) bm_cache[i] = 0;
    bm_dirty = 0;
    if (ata2_read_sectors(SB_LBA, 1, sec) || get_u32(sec) != MAGIC) {
        printf("mfs: no filesystem on disk, formatting 31.5MB...\n");
        if (mfs_format() == 0) printf("mfs: formatted (512 inodes, 63000 blocks)\n");
        else printf("mfs: format FAILED\n");
        return;
    }
    if (ata2_read_sectors(BM_LBA, 16, bm_cache)) {
        printf("mfs: bitmap read failed, reformatting...\n");
        mfs_format();
        return;
    }
    printf("mfs: mounted (512 inodes, 63000 data blocks)\n");
}

int mfs_mkdir(const char *path) {
    char name[NAME_MAX + 2];
    u32 parent;
    if (parent_of(path, &parent, name)) return -1;
    if (walk(path) >= 0) return -2;      /* 已经存在 */
    int ino = -1;
    for (u32 i = 1; i < MFS_INODES; i++) {
        struct mfs_inode t;
        if (inode_read(i, &t)) return -1;
        if (t.type == 0) { ino = (int)i; break; }
    }
    if (ino < 0) return -3;              /* inode 用完 */
    struct mfs_inode nd;
    nd.size = 0; nd.type = T_DIR; nd.indirect = 0;
    for (int i = 0; i < 11; i++) nd.direct[i] = 0;
    if (inode_write((u32)ino, &nd)) return -1;
    if (dir_add(parent, name, (u32)ino)) return -1;
    bm_flush();
    return 0;
}

int mfs_ls(const char *path) {
    int d = walk(path);
    if (d < 0) return -1;
    struct mfs_inode din;
    if (inode_read((u32)d, &din)) return -1;
    if (din.type != T_DIR) return -1;
    u32 blocks = (din.size + 511) / 512;
    int any = 0;
    for (u32 b = 0; b < blocks; b++) {
        u32 phys = file_block_no(&din, b);
        if (!phys) break;
        if (ata2_read_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
        for (u32 off = 0; off < 512; off += DIRENT_LEN) {
            u32 ino = get_u32(iobuf + off);
            if (!ino) continue;
            any = 1;
            struct mfs_inode t;
            char tag = ' ';
            u32 sz = 0;
            if (inode_read(ino, &t) == 0) {
                tag = (t.type == T_DIR) ? '/' : ' ';
                sz = t.size;
            }
            printf("  %s%c  (%d B)\n", (const char *)(iobuf + off + 4), tag, sz);
        }
    }
    if (!any) printf("  (empty)\n");
    return 0;
}

/* 整文件写入（新建或覆盖）。0 成功 */
int mfs_write_file(const char *path, const void *data, u32 len) {
    if (len > MFS_MAXFILE) return -2;                   /* v1.50：3MB（原 69.5KB） */
    char name[NAME_MAX + 2];
    u32 parent;
    if (parent_of(path, &parent, name)) return -1;
    int existing = walk(path);
    int is_new = (existing < 0);        /* v1.65：记下是不是新文件，老文件别重复挂目录项 */
    struct mfs_inode in;
    if (existing >= 0) {
        if (inode_read((u32)existing, &in)) return -1;
        if (in.type == T_DIR) return -3;                /* 目录不能当文件写 */
        file_free_blocks(&in);
    } else {
        int ino = -1;
        for (u32 i = 1; i < MFS_INODES; i++) {
            struct mfs_inode t;
            if (inode_read(i, &t)) return -1;
            if (t.type == 0) { ino = (int)i; break; }
        }
        if (ino < 0) return -4;                         /* inode 用完 */
        in.size = 0; in.type = T_FILE; in.indirect = 0;
        for (int i = 0; i < 11; i++) in.direct[i] = 0;
        existing = ino;
    }
    u32 blocks = (len + 511) / 512;
    for (u32 b = 0; b < blocks; b++) {
        int nb = block_alloc();
        if (nb < 0) { file_free_blocks(&in); inode_write((u32)existing, &in); return -5; }
        u32 off = b * 512;
        u32 n = len - off < 512 ? len - off : 512;
        for (u32 k = 0; k < 512; k++) iobuf[k] = 0;
        for (u32 k = 0; k < n; k++) iobuf[k] = ((const u8 *)data)[off + k];
        if (file_block_set(&in, b, (u32)nb) ||
            ata2_write_sectors(DATA_LBA + nb, 1, iobuf)) {
            file_free_blocks(&in); inode_write((u32)existing, &in); return -5;
        }
    }
    in.size = len;
    if (inode_write((u32)existing, &in)) return -5;
    if (existing == 0 || !is_new) { bm_flush(); return 0; }
    /* 新文件：挂进父目录（老文件 v1.65 起不再重复挂，修目录项翻倍的 bug） */
    if (dir_add(parent, name, (u32)existing)) {
        /* 目录项没挂上：回滚，免得留孤儿 inode */
        file_free_blocks(&in);
        in.type = 0;
        inode_write((u32)existing, &in);
        return -5;
    }
    bm_flush();
    return 0;
}

/* 整文件读出。返回读到的字节数，-1 = 没有 */
int mfs_read_file(const char *path, void *buf, u32 cap) {
    int ino = walk(path);
    if (ino < 0) return -1;
    struct mfs_inode in;
    if (inode_read((u32)ino, &in)) return -1;
    if (in.type != T_FILE) return -1;
    u32 n = in.size < cap ? in.size : cap;
    u32 blocks = (n + 511) / 512;
    for (u32 b = 0; b < blocks; b++) {
        u32 phys = file_block_no(&in, b);
        if (!phys) return -1;
        if (ata2_read_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
        u32 off = b * 512;
        u32 c = n - off < 512 ? n - off : 512;
        for (u32 k = 0; k < c; k++) ((u8 *)buf)[off + k] = iobuf[k];
    }
    return (int)n;
}

/* 删文件或空目录。0 成功 */
int mfs_rm(const char *path) {
    char name[NAME_MAX + 2];
    u32 parent;
    if (parent_of(path, &parent, name)) return -1;
    int ino = walk(path);
    if (ino < 0) return -1;
    if (ino == 0) return -2;             /* 根目录不能删 */
    struct mfs_inode in;
    if (inode_read((u32)ino, &in)) return -1;
    if (in.type == T_DIR) {
        /* 目录必须为空才让删 */
        u32 blocks = (in.size + 511) / 512;
        for (u32 b = 0; b < blocks; b++) {
            u32 phys = file_block_no(&in, b);
            if (!phys) break;
            if (ata2_read_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
            for (u32 off = 0; off < 512; off += DIRENT_LEN)
                if (get_u32(iobuf + off)) return -3;    /* 里面还有东西 */
        }
    }
    file_free_blocks(&in);
    in.type = 0;
    if (inode_write((u32)ino, &in)) return -1;
    /* 从父目录里抹掉目录项 */
    struct mfs_inode din;
    if (inode_read(parent, &din)) return -1;
    u32 blocks = (din.size + 511) / 512;
    for (u32 b = 0; b < blocks; b++) {
        u32 phys = file_block_no(&din, b);
        if (!phys) break;
        if (ata2_read_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
        for (u32 off = 0; off < 512; off += DIRENT_LEN) {
            if (get_u32(iobuf + off) == (u32)ino &&
                s_eq((const char *)(iobuf + off + 4), name)) {
                put_u32(iobuf + off, 0);
                int r = ata2_write_sectors(DATA_LBA + phys, 1, iobuf);
                bm_flush();
                return r;
            }
        }
    }
    return 0;
}

/* ---- v1.19：VFS 接口（vfs.c 调，按 inode 粒度读写） ----
 * 以前只有「整文件读写」（mfs_write_file/mfs_read_file），
 * 程序要的是 open/read/write/lseek 这种流式操作——中间得有
 * 一层按偏移读写、按需扩块的接口，就是下面这组。 */

/* 路径 → inode 号。不存在返回 -1 */
int mfs_vfs_lookup(const char *path) {
    return walk(path);
}

/* 新建文件，返回 inode 号。-2 = 已存在，-3 = inode 用完 */
int mfs_vfs_create(const char *path) {
    char name[NAME_MAX + 2];
    u32 parent;
    if (parent_of(path, &parent, name)) return -1;
    if (walk(path) >= 0) return -2;
    int ino = -1;
    for (u32 i = 1; i < MFS_INODES; i++) {
        struct mfs_inode t;
        if (inode_read(i, &t)) return -1;
        if (t.type == 0) { ino = (int)i; break; }
    }
    if (ino < 0) return -3;
    struct mfs_inode nd;
    nd.size = 0; nd.type = T_FILE; nd.indirect = 0;
    for (int i = 0; i < 11; i++) nd.direct[i] = 0;
    if (inode_write((u32)ino, &nd)) return -1;
    if (dir_add(parent, name, (u32)ino)) {
        /* 目录项没挂上：回滚，别留孤儿 inode */
        nd.type = 0;
        inode_write((u32)ino, &nd);
        return -1;
    }
    bm_flush();
    return ino;
}

/* 文件大小。-1 = 不是文件 */
int mfs_vsize(int ino) {
    struct mfs_inode in;
    if (ino < 0 || inode_read((u32)ino, &in) || in.type != T_FILE) return -1;
    return (int)in.size;
}

/* ---- v1.25：目录操作三件套（vfs.c 的 getdents64/rename 用）----
 * 以前 mfs 只有「整文件」和「按偏移读写」两种粒度，程序想列目录
 * （readdir）没有门：mfs_ls 是直接打印，没法变成系统调用的返回值。
 * 下面按 inode 粒度补上：查类型/大小、逐项遍历、改名。 */

/* 按 inode 查类型和大小（目录也算大小）。0 成功，-1 没有 */
int mfs_vstat(int ino, int *type, u32 *size) {
    struct mfs_inode in;
    if (ino < 0 || inode_read((u32)ino, &in)) return -1;
    if (type) *type = in.type;
    if (size) *size = in.size;
    return 0;
}

/* 逐项遍历目录：从第 *poff 个 32 字节槽位开始找下一条有效目录项。
 * 找到返回 1：名字拷进 out_name（调用方给 NAME_MAX+2 字节），
 * *out_type = T_FILE/T_DIR，*out_ino = 该项 inode 号，*poff 推进；
 * 目录读完返回 0；参数错或不是目录返回 -1。 */
int mfs_vreaddir(int ino, u32 *poff, char *out_name, int *out_type, u32 *out_ino) {
    struct mfs_inode din;
    if (ino < 0 || !poff || !out_name || !out_type || !out_ino) return -1;
    if (inode_read((u32)ino, &din) || din.type != T_DIR) return -1;
    u32 slot = *poff;
    u32 blocks = (din.size + 511) / 512;
    u32 total = blocks * (512 / DIRENT_LEN);
    for (; slot < total; slot++) {
        u32 b = slot / (512 / DIRENT_LEN);
        u32 off = (slot % (512 / DIRENT_LEN)) * DIRENT_LEN;
        u32 phys = file_block_no(&din, b);
        if (!phys) break;
        if (ata2_read_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
        u32 eino = get_u32(iobuf + off);
        if (!eino) continue;                     /* 空槽位（删过）跳过 */
        int k = 0;
        for (; k < NAME_MAX + 1; k++) {
            out_name[k] = (char)iobuf[off + 4 + k];
            if (!out_name[k]) break;
        }
        out_name[NAME_MAX + 1] = 0;
        struct mfs_inode t;
        *out_type = (inode_read(eino, &t) == 0) ? t.type : T_FILE;
        *out_ino = eino;
        *poff = slot + 1;
        return 1;
    }
    return 0;
}

/* 改名/挪动（同一棵 MFS 树内）。0 成功；
 * -1 路径坏/不存在，-2 目标已存在，-3 根目录不让动 */
int mfs_rename(const char *oldp, const char *newp) {
    char oldname[NAME_MAX + 2], newname[NAME_MAX + 2];
    u32 oldparent, newparent;
    int ino = walk(oldp);
    if (ino < 0) return -1;
    if (ino == 0) return -3;                     /* 根目录不能改名 */
    if (parent_of(oldp, &oldparent, oldname)) return -1;
    if (parent_of(newp, &newparent, newname)) return -1;
    if (walk(newp) >= 0) return -2;              /* 目标已存在 */
    /* 目录不能挪进自己肚子里（/d1 → /d1/x 会成环），按分量比前缀 */
    struct mfs_inode tin;
    if (inode_read((u32)ino, &tin) == 0 && tin.type == T_DIR) {
        int n = s_len(oldp);
        int m = s_len(newp);
        if (m >= n) {
            int same = 1;
            for (int i = 0; i < n; i++) if (oldp[i] != newp[i]) { same = 0; break; }
            if (same && (m == n || newp[n] == '/')) return -1;
        }
    }
    /* 从老父目录抹掉目录项，再挂到新父目录 */
    struct mfs_inode din;
    if (inode_read(oldparent, &din)) return -1;
    u32 blocks = (din.size + 511) / 512;
    int removed = 0;
    for (u32 b = 0; b < blocks && !removed; b++) {
        u32 phys = file_block_no(&din, b);
        if (!phys) break;
        if (ata2_read_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
        for (u32 off = 0; off < 512; off += DIRENT_LEN) {
            if (get_u32(iobuf + off) == (u32)ino &&
                s_eq((const char *)(iobuf + off + 4), oldname)) {
                put_u32(iobuf + off, 0);
                if (ata2_write_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
                removed = 1;
                break;
            }
        }
    }
    if (!removed) return -1;
    if (dir_add(newparent, newname, (u32)ino)) {
        /* 挂新目录失败：回滚，把老目录项补回去，别把文件弄丢 */
        dir_add(oldparent, oldname, (u32)ino);
        return -1;
    }
    bm_flush();
    return 0;
}

/* 从 off 读 len 字节。返回实际读到多少（到文件尾就短读） */
int mfs_vread(int ino, u32 off, void *buf, u32 len) {
    struct mfs_inode in;
    if (inode_read((u32)ino, &in) || in.type != T_FILE) return -1;
    if (off >= in.size) return 0;
    u32 n = in.size - off < len ? in.size - off : len;
    u32 done = 0;
    while (done < n) {
        u32 bno = (off + done) / 512;
        u32 boff = (off + done) % 512;
        u32 c = 512 - boff;
        if (c > n - done) c = n - done;
        u32 phys = file_block_no(&in, bno);
        if (!phys) return -1;
        if (ata2_read_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
        for (u32 k = 0; k < c; k++) ((u8 *)buf)[done + k] = iobuf[boff + k];
        done += c;
    }
    return (int)n;
}

/* 从 off 写 len 字节，按需扩块，写完更新 size。
 * 新块整块清零，老块读改写（块内别的字节别丢）。 */
int mfs_vwrite(int ino, u32 off, const void *buf, u32 len) {
    struct mfs_inode in;
    if (inode_read((u32)ino, &in) || in.type != T_FILE) return -1;
    if (off + len > MFS_MAXFILE) return -2;             /* v1.50：3MB（原 69.5KB） */
    u32 done = 0;
    while (done < len) {
        u32 bno = (off + done) / 512;
        u32 boff = (off + done) % 512;
        u32 c = 512 - boff;
        if (c > len - done) c = len - done;
        int fresh = 0;
        u32 phys = file_block_no(&in, bno);
        if (!phys) {
            int nb = block_alloc();
            if (nb < 0) return -2;                      /* 盘满 */
            if (file_block_set(&in, bno, (u32)nb)) {
                block_free((u32)nb);
                inode_write((u32)ino, &in);
                bm_flush();
                return -2;
            }
            phys = (u32)nb;
            fresh = 1;
        }
        if (fresh || c == 512) {
            for (int k = 0; k < 512; k++) iobuf[k] = 0;
        } else {
            if (ata2_read_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
        }
        for (u32 k = 0; k < c; k++) iobuf[boff + k] = ((const u8 *)buf)[done + k];
        if (ata2_write_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
        done += c;
    }
    if (off + len > in.size) in.size = off + len;
    if (inode_write((u32)ino, &in)) return -1;
    bm_flush();
    return (int)len;
}

/* 清空文件（O_TRUNC 用）：数据块全还回去，size 归零 */
int mfs_vtruncate(int ino) {
    struct mfs_inode in;
    if (ino < 0 || inode_read((u32)ino, &in) || in.type != T_FILE) return -1;
    if (in.size == 0) return 0;
    file_free_blocks(&in);
    if (inode_write((u32)ino, &in)) return -1;
    bm_flush();
    return 0;
}

void mfs_info(void) {
    u32 used = 0;
    for (u32 i = 0; i < MFS_BLOCKS; i++)
        if (bm_cache[i >> 3] & (1 << (i & 7))) used++;
    u32 ino_used = 0;
    for (u32 i = 0; i < MFS_INODES; i++) {
        struct mfs_inode t;
        if (inode_read(i, &t) == 0 && t.type) ino_used++;
    }
    printf("mfs: on disk LBA %d, %d/%d blocks used, %d/%d inodes\n",
           MFS_LBA, used, MFS_BLOCKS, ino_used, MFS_INODES);
    printf("     max file 3MB, data survives reboot\n");
}

/* 开机挂载入口（kernel.c 调） */
void mfs_mount(void) {
    mfs_init();
}
