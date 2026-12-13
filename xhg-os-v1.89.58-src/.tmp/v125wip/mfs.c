/* ============================================================
 * MiniOS v1.15 — MFS 磁盘文件系统
 * 第一个真正的文件系统：数据落盘，关机重启还在。
 * 之前的 fs.c 是内存盘（关机就没），disk2.c 只会整文件搬运；
 * MFS 有超级块、块位图、inode 表和目录树，放在第一块盘
 * 高位区域（LBA 8192 起，4MB），跟引导/内核/程序区互不干扰。
 *
 * 布局：
 *   LBA 8192        超级块（1 扇区）
 *   LBA 8193~8194   块位图（8192 个数据块 → 1KB → 2 扇区）
 *   LBA 8195~8202   inode 表（64 个 × 64B = 4KB → 8 扇区）
 *   LBA 8203 起     数据区（8192 块 × 512B = 4MB）
 *
 * inode：64 字节，11 个直接块 + 1 个一级间接块，
 * 单文件上限 11*512 + 128*512 = 69.5KB。
 * 目录也是文件：内容是一串 32 字节目录项 {inode 号, 名字}，
 * 根目录固定是 0 号 inode。
 * ============================================================ */
#include "kernel.h"

/* ---- 磁盘布局 ---- */
#define MFS_LBA        8192
#define MFS_BLOCKS     8192              /* 数据块总数（4MB） */
#define MFS_INODES     64
#define SB_LBA         (MFS_LBA)         /* 超级块 */
#define BM_LBA         (MFS_LBA + 1)     /* 位图，2 扇区 */
#define INO_LBA        (MFS_LBA + 3)     /* inode 表，8 扇区 */
#define DATA_LBA       (MFS_LBA + 11)    /* 数据区起点 */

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
};

#define DIRENT_LEN  32
#define NAME_MAX    27

/* ---- 静态缓冲（内核堆只有 64KB，别去挤） ---- */
static u8  bm_cache[1024];               /* 位图缓存：8192 块 = 1KB */
static u8  iobuf[512];                   /* 数据块中转 */
static u8  indbuf[512];                  /* 间接块中转 */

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
    if (ata_read_sectors(lba, 1, sec)) return -1;
    const u8 *p = sec + (no % 8) * 64;
    out->size = get_u32(p);
    out->type = p[4];
    for (int i = 0; i < 11; i++) out->direct[i] = get_u32(p + 8 + i * 4);
    out->indirect = get_u32(p + 52);
    return 0;
}

static int inode_write(u32 no, const struct mfs_inode *in) {
    if (no >= MFS_INODES) return -1;
    u32 lba = INO_LBA + no / 8;
    u8 sec[512];
    if (ata_read_sectors(lba, 1, sec)) return -1;   /* 同扇区别的 inode 别丢 */
    u8 *p = sec + (no % 8) * 64;
    put_u32(p, in->size);
    p[4] = in->type;
    for (int i = 5; i < 8; i++) p[i] = 0;           /* 填充对齐 */
    for (int i = 0; i < 11; i++) put_u32(p + 8 + i * 4, in->direct[i]);
    put_u32(p + 52, in->indirect);
    for (int i = 56; i < 64; i++) p[i] = 0;
    return ata_write_sectors(lba, 1, sec);
}

/* ---- 位图：分配 / 释放 ---- */
static void bm_flush(void) {
    if (bm_dirty) { ata_write_sectors(BM_LBA, 2, bm_cache); bm_dirty = 0; }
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
    if (i >= 128 || !in->indirect) return 0;
    if (ata_read_sectors(DATA_LBA + in->indirect, 1, indbuf)) return 0;
    return get_u32(indbuf + i * 4);
}

/* 给文件第 n 块分配物理块并登记（间接块按需建） */
static int file_block_set(struct mfs_inode *in, u32 n, u32 phys) {
    if (n < 11) {
        in->direct[n] = phys;
        return 0;
    }
    u32 i = n - 11;
    if (i >= 128) return -1;             /* 超单文件上限 */
    if (!in->indirect) {
        int b = block_alloc();
        if (b < 0) return -1;
        for (int k = 0; k < 512; k++) indbuf[k] = 0;
        if (ata_write_sectors(DATA_LBA + b, 1, indbuf)) return -1;
        in->indirect = (u32)b;
    }
    if (ata_read_sectors(DATA_LBA + in->indirect, 1, indbuf)) return -1;
    put_u32(indbuf + i * 4, phys);
    return ata_write_sectors(DATA_LBA + in->indirect, 1, indbuf);
}

/* 释放文件占的所有数据块（含间接块本身） */
static void file_free_blocks(struct mfs_inode *in) {
    for (int i = 0; i < 11; i++)
        if (in->direct[i]) { block_free(in->direct[i]); in->direct[i] = 0; }
    if (in->indirect) {
        if (ata_read_sectors(DATA_LBA + in->indirect, 1, indbuf) == 0)
            for (u32 k = 0; k < 128; k++) {
                u32 b = get_u32(indbuf + k * 4);
                if (b) block_free(b);
            }
        block_free(in->indirect);
        in->indirect = 0;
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
        if (name[0] == '.' && name[1] == 0) {        /* v1.25：当前目录原地踏步 */
            while (*p == '/') p++;
            continue;
        }
        /* 在当前目录里找 name */
        struct mfs_inode din;
        if (inode_read(cur, &din)) return -1;
        if (din.type != T_DIR) return -1;
        int found = -1;
        u32 blocks = (din.size + 511) / 512;
        for (u32 b = 0; b < blocks && found < 0; b++) {
            u32 phys = file_block_no(&din, b);
            if (!phys) break;
            if (ata_read_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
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
        if (ata_read_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
        for (u32 off = 0; off < 512; off += DIRENT_LEN) {
            if (!get_u32(iobuf + off)) {
                put_u32(iobuf + off, ino);
                for (int k = 0; k < NAME_MAX + 1; k++) iobuf[off + 4 + k] = 0;
                for (int k = 0; name[k]; k++) iobuf[off + 4 + k] = name[k];
                return ata_write_sectors(DATA_LBA + phys, 1, iobuf);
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
        return ata_write_sectors(DATA_LBA + nb, 1, iobuf);
    }
    /* 最后一块还有半截空间：写进最后一块的尾部 */
    u32 phys = file_block_no(&din, blocks - 1);
    if (!phys) return -1;
    if (ata_read_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
    u32 off = din.size % 512;
    put_u32(iobuf + off, ino);
    for (int k = 0; k < NAME_MAX + 1; k++) iobuf[off + 4 + k] = 0;
    for (int k = 0; name[k]; k++) iobuf[off + 4 + k] = name[k];
    din.size += DIRENT_LEN;
    if (inode_write(dir, &din)) return -1;
    return ata_write_sectors(DATA_LBA + phys, 1, iobuf);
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
    if (ata_write_sectors(SB_LBA, 1, sec)) return -1;

    for (int i = 0; i < 1024; i++) bm_cache[i] = 0;
    bm_dirty = 1;
    bm_flush();

    for (int i = 0; i < 8; i++) {
        for (int k = 0; k < 512; k++) sec[k] = 0;
        if (ata_write_sectors(INO_LBA + i, 1, sec)) return -1;
    }
    /* 0 号 = 根目录 */
    struct mfs_inode root;
    root.size = 0; root.type = T_DIR; root.indirect = 0;
    for (int i = 0; i < 11; i++) root.direct[i] = 0;
    return inode_write(0, &root);
}

void mfs_init(void) {
    u8 sec[512];
    for (int i = 0; i < 1024; i++) bm_cache[i] = 0;
    bm_dirty = 0;
    if (ata_read_sectors(SB_LBA, 1, sec) || get_u32(sec) != MAGIC) {
        printf("mfs: no filesystem on disk, formatting 4MB...\n");
        if (mfs_format() == 0) printf("mfs: formatted (64 inodes, 8192 blocks)\n");
        else printf("mfs: format FAILED\n");
        return;
    }
    if (ata_read_sectors(BM_LBA, 2, bm_cache)) {
        printf("mfs: bitmap read failed, reformatting...\n");
        mfs_format();
        return;
    }
    printf("mfs: mounted (64 inodes, 8192 data blocks)\n");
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
        if (ata_read_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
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
    if (len > 11 * 512 + 128 * 512) return -2;          /* 超单文件上限 */
    char name[NAME_MAX + 2];
    u32 parent;
    if (parent_of(path, &parent, name)) return -1;
    int existing = walk(path);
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
            ata_write_sectors(DATA_LBA + nb, 1, iobuf)) {
            file_free_blocks(&in); inode_write((u32)existing, &in); return -5;
        }
    }
    in.size = len;
    if (inode_write((u32)existing, &in)) return -5;
    if (existing == 0) { bm_flush(); return 0; }
    /* 新文件：挂进父目录（已存在的文件目录项不用动） */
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
        if (ata_read_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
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
            if (ata_read_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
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
        if (ata_read_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
        for (u32 off = 0; off < 512; off += DIRENT_LEN) {
            if (get_u32(iobuf + off) == (u32)ino &&
                s_eq((const char *)(iobuf + off + 4), name)) {
                put_u32(iobuf + off, 0);
                int r = ata_write_sectors(DATA_LBA + phys, 1, iobuf);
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
        if (ata_read_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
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
    if (off + len > 11 * 512 + 128 * 512) return -2;    /* 超单文件上限 */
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
            if (ata_read_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
        }
        for (u32 k = 0; k < c; k++) iobuf[boff + k] = ((const u8 *)buf)[done + k];
        if (ata_write_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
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

/* ---- v1.25：类型与大小查询（fstatat 判目录用） ----
 * 返回 0 成功；type：1=文件 2=目录 */
int mfs_vstat(int ino, u32 *size, int *type) {
    struct mfs_inode in;
    if (ino < 0 || inode_read((u32)ino, &in) || !in.type) return -1;
    if (size) *size = in.size;
    if (type) *type = (int)in.type;
    return 0;
}

/* ---- v1.25：目录项遍历（getdents64 底座） ----
 * 取目录文件里第 idx 个有效目录项（0 起，跳过空洞）。
 * 返回 1 = 拿到；0 = 越过末尾（没有更多）；-1 = 出错或不是目录。 */
int mfs_vreaddir(int ino, int idx, char *name_out, u32 *ent_ino) {
    struct mfs_inode in;
    if (ino < 0 || inode_read((u32)ino, &in) || in.type != T_DIR) return -1;
    int seen = 0;
    u32 blocks = (in.size + 511) / 512;
    for (u32 b = 0; b < blocks; b++) {
        u32 phys = file_block_no(&in, b);
        if (!phys) break;
        if (ata_read_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
        for (u32 off = 0; off < 512; off += DIRENT_LEN) {
            u32 e = get_u32(iobuf + off);
            if (!e) continue;
            if (seen == idx) {
                int k = 0;
                for (; k < NAME_MAX && iobuf[off + 4 + k]; k++)
                    name_out[k] = (char)iobuf[off + 4 + k];
                name_out[k] = 0;
                if (ent_ino) *ent_ino = e;
                return 1;
            }
            seen++;
        }
    }
    return 0;
}

/* 从目录里抹掉一条目录项（rename 搬家用；不释放 inode/数据块） */
static int dir_remove(u32 dir, const char *name, u32 ino) {
    struct mfs_inode din;
    if (inode_read(dir, &din) || din.type != T_DIR) return -1;
    u32 blocks = (din.size + 511) / 512;
    for (u32 b = 0; b < blocks; b++) {
        u32 phys = file_block_no(&din, b);
        if (!phys) break;
        if (ata_read_sectors(DATA_LBA + phys, 1, iobuf)) return -1;
        for (u32 off = 0; off < 512; off += DIRENT_LEN) {
            if (get_u32(iobuf + off) == ino &&
                s_eq((const char *)(iobuf + off + 4), name)) {
                put_u32(iobuf + off, 0);
                return ata_write_sectors(DATA_LBA + phys, 1, iobuf);
            }
        }
    }
    return -1;
}

/* ---- v1.25：改名（同一棵 MFS 树内搬目录项，数据块原地不动） ----
 * 0 成功；-1 路径错，-2 源不存在，-3 目标已存在 */
int mfs_vrename(const char *oldp, const char *newp) {
    char oname[NAME_MAX + 2], nname[NAME_MAX + 2];
    u32 oparent, nparent;
    int ino = walk(oldp);
    if (ino < 0) return -2;
    if (ino == 0) return -1;             /* 根目录不能改名 */
    if (parent_of(oldp, &oparent, oname)) return -1;
    if (parent_of(newp, &nparent, nname)) return -1;
    if (walk(newp) >= 0) return -3;      /* 目标已存在 */
    /* 先在新目录挂上，再从旧目录摘掉——顺序反了中断会丢文件 */
    if (dir_add(nparent, nname, (u32)ino)) return -1;
    if (dir_remove(oparent, oname, (u32)ino)) return -1;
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
    printf("     max file 69.5KB, data survives reboot\n");
}

/* 开机挂载入口（kernel.c 调） */
void mfs_mount(void) {
    mfs_init();
}
