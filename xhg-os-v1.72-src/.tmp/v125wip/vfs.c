/* ============================================================
 * MiniOS v1.19 — fd 表 + VFS（虚拟文件系统）
 * 以前兼容层只会两件事：write(1) 画屏、read(0) 收键盘——
 * 程序想开个文件？没门。这一版给每个进程发一张 fd 表：
 *
 *   程序手里的 fd（小整数） → 自己 fd 表的格子 → 全局文件池
 *   里的一条「打开文件」记录 → 控制台 或 MFS 磁盘文件。
 *
 * 中间这层「格子 → 记录」就是 VFS 的核心：上层的 open/read/
 * write 不用关心底下是屏幕还是磁盘，换文件系统也只动下半层。
 * 跟真 Linux 同一个思路（真 Linux 的 file 结构连概念都同名）。
 *
 * 生命周期：
 *   - 进程建档：0/1/2 三个格子接上控制台（stdin/stdout/stderr）；
 *   - fork：格子照抄，MFS 文件记录引用数 +1（父子共用一条记录，
 *     连读写偏移都共用——真 Linux 就是这个行为）；
 *   - 退出：引用数 -1，归零才真正释放。控制台是静态单例，
 *     永不释放。
 * ============================================================ */
#include "kernel.h"

#define NFILE 24                /* 全局文件池大小 */
#define F_CONSOLE 1
#define F_MFS     2
#define F_RAW     3             /* v1.20：裸盘大文件（ld.so / libc.so.6，整块放扇区里） */
#define F_PIPE    4             /* v1.22：管道（读端/写端两条记录共用一个缓冲） */

/* ---- v1.22：管道缓冲池 ----
 * pipe() 发一个环形缓冲，读端/写端各领一条文件记录指着它。
 * eof：写端记录全部关闭后置 1——读端读到「空 + eof」就是 EOF。
 * nreaders/nwriters：两端各自的记录引用数（fork 会 +1），全零
 * 才回收槽位。 */
#define PIPESZ 512
#define NPIPE  4
struct pipebuf {
    int inuse;
    u8 data[PIPESZ];            /* 环形缓冲 */
    u32 head;                   /* 读位置 */
    u32 len;                    /* 现存字节数 */
    int eof;                    /* 写端全关 = 读端该见 EOF */
    int nreaders, nwriters;
};
static struct pipebuf ppool[NPIPE];

static void pipe_addref(struct file *f);   /* 定义在文件池之后 */
static void pipe_release(struct file *f);

/* open(2) 的 flags（只做用得上的几位） */
#define O_CREAT   0x40
#define O_TRUNC   0x200
#define O_APPEND  0x400

/* ---- v1.20：裸盘文件登记表 ----
 * 动态链接要用的 ld.so（约 230KB）和 libc.so.6（约 2.1MB）都远超
 * MFS 单文件上限（69.5KB），没法走 MFS。改用最原始的办法：整块
 * 写进磁盘的固定扇区，内核里挂一张「路径 → 扇区号」的小登记表。
 * VFS 的 open 认领这些路径，read/lseek/fstat 照常工作——上层
 * （ld.so）完全感觉不出底下不是正经文件系统。
 * 扇区号与 build_tmp.sh 里的 dd seek 一一对应，改一处要同步另一处。 */
struct rawfile { const char *path; u32 lba; };
static const struct rawfile rawtab[] = {
    { "/lib64/ld-linux-x86-64.so.2",      RAW_LD_LBA },
    { "/lib/x86_64-linux-gnu/libc.so.6",  RAW_LIBC_LBA },
    { "/lib64/libc.so.6",                 RAW_LIBC_LBA },   /* 备用路径 */
};
#define NRAW (int)(sizeof(rawtab) / sizeof(rawtab[0]))

static int str_eq(const char *a, const char *b) {
    for (int i = 0; a[i] || b[i]; i++)
        if (a[i] != b[i]) return 0;
    return 1;
}

static int rawfile_lookup(const char *path) {
    for (int i = 0; i < NRAW; i++)
        if (str_eq(path, rawtab[i].path)) return i;
    return -1;
}

/* 裸盘文件大小：问 elf.c（它认识 ELF 头），取 LOAD 段文件尾最大值 */
static u32 rawfile_size(u32 lba) {
    return elf_rawfile_size(lba);
}

/* 裸盘读：从 lba 起第 off 字节读 n 字节进 dst（弹跳缓冲中转） */
static long raw_read(u32 lba, u64 off, u8 *dst, u32 n) {
    static u8 rbounce[8192];
    u32 done = 0;
    while (done < n) {
        u32 sec = lba + (u32)((off + done) / 512);
        u32 skip = (u32)((off + done) & 511);
        u32 nsec = 16;
        if ((u64)skip + (n - done) < (u64)nsec * 512)
            nsec = (u32)((skip + (n - done) + 511) / 512);
        if (ata_read_sectors(sec, nsec, rbounce)) return -5;  /* -EIO */
        u32 chunk = nsec * 512 - skip;
        if (chunk > n - done) chunk = n - done;
        for (u32 k = 0; k < chunk; k++) dst[done + k] = rbounce[skip + k];
        done += chunk;
    }
    return (long)done;
}

struct file {
    int used;
    int refcnt;                 /* 几个进程的 fd 表指着这条记录 */
    int type;                   /* F_CONSOLE / F_MFS / F_RAW */
    u32 pos;                    /* 读写偏移（父子共用） */
    u32 ino;                    /* MFS inode 号 */
    u32 lba;                    /* v1.20：裸盘文件起始扇区 */
    u32 size;                   /* v1.20：裸盘文件大小 */
    int pipe_id;                /* v1.22：管道槽号（F_PIPE 用） */
    int pipe_end;               /* v1.22：0=读端 1=写端 */
};

static struct file fpool[NFILE];

/* 控制台单例：0/1/2 三个格子共用这一条记录，永不释放 */
static struct file console_desc = { 1, 1, F_CONSOLE, 0, 0 };

/* ---- 进程建档：0/1/2 接控制台，其余格子清空 ---- */
void vfs_proc_init(struct proc *p) {
    for (int i = 0; i < NOFILE; i++) p->fds[i] = 0;
    p->fds[0] = &console_desc;
    p->fds[1] = &console_desc;
    p->fds[2] = &console_desc;
}

/* ---- fork：拷格子；MFS 记录引用数 +1，管道记录走 addref ---- */
void vfs_proc_fork(struct proc *child, struct proc *parent) {
    for (int i = 0; i < NOFILE; i++) {
        child->fds[i] = parent->fds[i];
        if (child->fds[i] && child->fds[i]->type == F_MFS)
            child->fds[i]->refcnt++;
        else if (child->fds[i] && child->fds[i]->type == F_PIPE)
            pipe_addref(child->fds[i]);
    }
}

/* ---- 退出：MFS/管道记录引用数 -1，归零释放 ---- */
void vfs_proc_exit(struct proc *p) {
    for (int i = 0; i < NOFILE; i++) {
        struct file *f = p->fds[i];
        if (f && f->type == F_MFS && --f->refcnt <= 0) {
            f->used = 0;
            f->refcnt = 0;
        }
        if (f && f->type == F_PIPE) pipe_release(f);
        p->fds[i] = 0;
    }
}

/* ---- 从 fd 表取记录，没这个 fd 返回 0 ---- */
static struct file *fd_get(int fd) {
    struct proc *p = (struct proc *)proc_cur();
    if (!p || fd < 0 || fd >= NOFILE || !p->fds[fd]) return 0;
    return p->fds[fd];
}

/* ---- v1.22：管道 ----
 * pipe() 发一个环形缓冲 + 读/写两条文件记录。写端把字节塞进缓冲，
 * 读端取走；缓冲空时读端睡一觉等数据，写端全关了读端才见 EOF。
 * fork 时子进程继承两条记录，引用数各 +1；close/exit 时 -1，
 * 两端都归零才回收槽位——这样父进程关了写端、子进程还在写，
 * 管道也不会提前断。 */

static struct pipebuf *pipe_of(struct file *f) {
    return &ppool[f->pipe_id];
}

/* fork 继承：记录引用 +1，对应端的计数 +1 */
static void pipe_addref(struct file *f) {
    f->refcnt++;
    if (f->pipe_end) pipe_of(f)->nwriters++;
    else             pipe_of(f)->nreaders++;
}

/* close/exit 释放：引用 -1；写端全关置 eof（读端该见 EOF）；
 * 两端都归零才把槽位还回去 */
static void pipe_release(struct file *f) {
    if (--f->refcnt > 0) return;
    f->used = 0;
    f->refcnt = 0;
    struct pipebuf *pb = pipe_of(f);
    if (f->pipe_end) {
        if (--pb->nwriters <= 0) { pb->nwriters = 0; pb->eof = 1; }
    } else {
        if (--pb->nreaders <= 0) pb->nreaders = 0;
    }
    if (pb->nreaders == 0 && pb->nwriters == 0) pb->inuse = 0;
}

/* pipe(fildes)：fildes[0]=读端 fildes[1]=写端 */
long vfs_pipe(int *fildes) {
    struct proc *p = (struct proc *)proc_cur();
    if (!p) return -9;
    /* 进程 fd 表里找两个空格（fd0 < fd1） */
    int rfd = -1, wfd = -1;
    for (int i = 0; i < NOFILE; i++) {
        if (p->fds[i]) continue;
        if (rfd < 0) rfd = i;
        else { wfd = i; break; }
    }
    if (wfd < 0) return -24;                 /* -EMFILE：格子不够 */
    /* 全局文件池找两条记录 */
    struct file *rf = 0, *wf = 0;
    for (int i = 0; i < NFILE - 1; i++) {
        if (!fpool[i].used && !rf) rf = &fpool[i];
        else if (!fpool[i].used && !wf) { wf = &fpool[i]; break; }
    }
    if (!rf || !wf) return -24;
    /* 管道槽 */
    int slot = -1;
    for (int i = 0; i < NPIPE; i++)
        if (!ppool[i].inuse) { slot = i; break; }
    if (slot < 0) return -24;

    struct pipebuf *pb = &ppool[slot];
    pb->inuse = 1; pb->head = 0; pb->len = 0; pb->eof = 0;
    pb->nreaders = 1; pb->nwriters = 1;

    rf->used = 1; rf->refcnt = 1; rf->type = F_PIPE;
    rf->pipe_id = slot; rf->pipe_end = 0;
    wf->used = 1; wf->refcnt = 1; wf->type = F_PIPE;
    wf->pipe_id = slot; wf->pipe_end = 1;

    p->fds[rfd] = rf;
    p->fds[wfd] = wf;
    fildes[0] = rfd;
    fildes[1] = wfd;
    return 0;
}

/* dup/dup2：给 fd 办「分身卡」——newfd 也指向同一条记录。
 * newfd < 0 时自动找最小空格（dup 的用法）；目标格已有文件先关掉。 */
long vfs_dup2(int oldfd, int newfd) {
    struct proc *p = (struct proc *)proc_cur();
    struct file *f = fd_get(oldfd);
    if (!f) return -9;
    if (newfd < 0) {                         /* dup：找最小空格 */
        newfd = -1;
        for (int i = 0; i < NOFILE; i++)
            if (!p->fds[i]) { newfd = i; break; }
        if (newfd < 0) return -24;
    } else {
        if (newfd >= NOFILE) return -9;
        if (newfd == oldfd) return newfd;    /* dup2 语义：等于自己直接成 */
        if (p->fds[newfd]) vfs_close(newfd);
    }
    p->fds[newfd] = f;
    if (f->type == F_MFS) f->refcnt++;
    else if (f->type == F_PIPE) pipe_addref(f);
    return newfd;
}

/* ---- open：不存在看 O_CREAT，O_TRUNC 清空，O_APPEND 定位到尾 ----
 * v1.20：先查裸盘登记表（ld.so/libc.so.6），再走 MFS。 */
long vfs_open(const char *path, int flags) {
    struct proc *p = (struct proc *)proc_cur();
    if (!p) return -9;                       /* -EBADF：裸程序没档案 */
    int fd = -1;
    for (int i = 0; i < NOFILE; i++)
        if (!p->fds[i]) { fd = i; break; }
    if (fd < 0) return -24;                  /* -EMFILE：格子用完 */

    struct file *f = 0;
    for (int i = 0; i < NFILE; i++)
        if (!fpool[i].used) { f = &fpool[i]; break; }
    if (!f) return -24;

    int ridx = rawfile_lookup(path);
    if (ridx >= 0) {                         /* v1.20：裸盘大文件 */
        f->used = 1; f->refcnt = 1; f->type = F_RAW;
        f->lba = rawtab[ridx].lba;
        f->size = rawfile_size(f->lba);
        f->pos = (flags & O_APPEND) ? f->size : 0;
        p->fds[fd] = f;
        return (long)fd;
    }

    int ino = mfs_vfs_lookup(path);
    if (ino < 0) {
        if (!(flags & O_CREAT)) return -2;   /* -ENOENT */
        ino = mfs_vfs_create(path);
        if (ino < 0) return -2;
    }

    f->used = 1; f->refcnt = 1; f->type = F_MFS; f->ino = (u32)ino;
    f->pos = (flags & O_APPEND) ? (u32)mfs_vsize(ino) : 0;
    if (flags & O_TRUNC) mfs_vtruncate(ino);
    p->fds[fd] = f;
    return (long)fd;
}

long vfs_close(int fd) {
    struct file *f = fd_get(fd);
    if (!f) return -9;
    struct proc *p = (struct proc *)proc_cur();
    p->fds[fd] = 0;
    if (f->type == F_PIPE) { pipe_release(f); return 0; }
    if (f->type == F_MFS && --f->refcnt <= 0) { f->used = 0; f->refcnt = 0; }
    return 0;
}

long vfs_read(int fd, void *buf, u32 n) {
    struct file *f = fd_get(fd);
    if (!f) return -9;
    if (f->type == F_CONSOLE) return -9;     /* 控制台读走 linuxabi 的键盘路径 */
    if (f->type == F_PIPE && f->pipe_end == 0) {   /* v1.22：管道读端 */
        struct pipebuf *pb = pipe_of(f);
        u32 got = 0;
        u8 *dst = (u8 *)buf;
        for (;;) {
            if (pb->len > 0) {               /* 有数据：拷走（环形可能跨尾，分两段） */
                u32 chunk = pb->len < (n - got) ? pb->len : (n - got);
                u32 first = PIPESZ - pb->head;
                if (first > chunk) first = chunk;
                for (u32 k = 0; k < first; k++) dst[got + k] = pb->data[pb->head + k];
                for (u32 k = first; k < chunk; k++)
                    dst[got + k] = pb->data[pb->head + k - PIPESZ];
                pb->head = (pb->head + chunk) % PIPESZ;
                pb->len -= chunk;
                got += chunk;
                return (long)got;            /* 读到就回，不贪多 */
            }
            if (pb->eof) return 0;           /* 空 + 写端全关 = EOF */
            if (got) return (long)got;
            /* 空且没 EOF：睡一觉等写端（syscall 进内核 IF=0，sti+hlt 配对） */
            u32 t0 = sys_ticks;
            for (;;) {
                asm volatile("sti");
                asm volatile("hlt");
                if (pb->len > 0 || pb->eof) break;
                if (sys_ticks - t0 > 500) return -11;   /* 5 秒没人喂 = EAGAIN */
            }
        }
    }
    if (f->type == F_PIPE) return -9;        /* 写端不能读 */
    if (f->type == F_RAW) {                  /* v1.20：裸盘大文件 */
        if (f->pos >= f->size) return 0;
        if (f->pos + n > f->size) n = f->size - f->pos;
        long r = raw_read(f->lba, f->pos, buf, n);
        if (r > 0) f->pos += (u32)r;
        return r;
    }
    long r = mfs_vread((int)f->ino, f->pos, buf, n);
    if (r > 0) f->pos += (u32)r;
    return r;
}

long vfs_write(int fd, const void *buf, u32 n) {
    struct file *f = fd_get(fd);
    if (!f) return -9;
    if (f->type == F_CONSOLE) {
        /* stdout/stderr：逐字符画屏（printf 遇 0 截断，不合 write 语义） */
        sched_hold(1);
        const char *cp = (const char *)buf;
        for (u32 i = 0; i < n; i++) console_putc(cp[i]);
        sched_hold(0);
        return (long)n;
    }
    if (f->type == F_PIPE && f->pipe_end == 1) {   /* v1.22：管道写端 */
        struct pipebuf *pb = pipe_of(f);
        if (pb->nreaders == 0) return -32;     /* -EPIPE：没人听了 */
        const u8 *src = (const u8 *)buf;
        u32 put = 0;
        while (put < n) {
            if (pb->len < PIPESZ) {            /* 有空位：塞进去（环形可能跨尾，分两段） */
                u32 wpos = (pb->head + pb->len) % PIPESZ;
                u32 space = PIPESZ - pb->len;
                u32 chunk = (n - put) < space ? (n - put) : space;
                u32 first = PIPESZ - wpos;
                if (first > chunk) first = chunk;
                for (u32 k = 0; k < first; k++) pb->data[wpos + k] = src[put + k];
                for (u32 k = first; k < chunk; k++)
                    pb->data[wpos + k - PIPESZ] = src[put + k];
                pb->len += chunk;
                put += chunk;
            } else {                           /* 满了：睡一觉等读端取走 */
                u32 t0 = sys_ticks;
                for (;;) {
                    asm volatile("sti");
                    asm volatile("hlt");
                    if (pb->len < PIPESZ || pb->nreaders == 0) break;
                    if (sys_ticks - t0 > 500) return -11; /* 5 秒没人取 = EAGAIN */
                }
                if (pb->nreaders == 0) return -32;
            }
        }
        return (long)put;
    }
    long r = mfs_vwrite((int)f->ino, f->pos, buf, n);
    if (r > 0) f->pos += (u32)r;
    return r;
}

/* ---- lseek：whence 0=SET 1=CUR 2=END ----
 * 从简：不许越过文件尾（真 Linux 允许稀疏文件，这里用不上）。 */
long vfs_lseek(int fd, long off, int whence) {
    struct file *f = fd_get(fd);
    if (!f) return -9;
    if (f->type == F_CONSOLE) return -29;    /* -ESPIPE：屏幕不能挪指针 */
    long size = (f->type == F_RAW) ? (long)f->size : (long)mfs_vsize((int)f->ino);
    u64 np;
    if (whence == 0)      np = (u64)off;
    else if (whence == 1) np = (u64)((long)f->pos + off);
    else                  np = (u64)(size + off);
    if (off < 0 && np > (u64)size) return -22;   /* 负偏移越界 */
    if (np > (u64)size) np = (u64)size;
    f->pos = (u32)np;
    return (long)np;
}

/* ---- fstat：填 x86-64 struct stat（144 字节）----
 * glibc 的 fopen 打开文件后会 fstat 一把（看块大小、是不是
 * 特殊文件），不实现它 fopen 直接失败。字段偏移按 glibc 布局：
 *   0 dev | 8 ino | 16 nlink | 24 mode | 48 size | 56 blksize | 64 blocks
 * v1.20：dev/ino 必须非零且唯一——ld.so 靠这对号码判断「这个文件
 * 是不是已经加载过」，全 0 会跟内核装的主程序（dev/ino=0）撞车，
 * ld.so 误以为 libc 已加载，直接关文件用空壳，动态链接全盘崩。 */
static void fill_stat(u8 *s, u32 size, int console, u64 ino, int is_dir) {
    for (int i = 0; i < 144; i++) s[i] = 0;
    /* v1.25：目录给 0x4000（S_IFDIR），文件 0x8000（S_IFREG） */
    u32 mode = console ? (0x2000u | 0620u)
             : is_dir  ? (0x4000u | 0755u)
                       : (0x8000u | 0644u);
    u32 dev = console ? 0 : 0x0801;                      /* st_dev：非零设备号 */
    s[0] = (u8)dev; s[1] = (u8)(dev >> 8);
    s[8] = (u8)ino; s[9] = (u8)(ino >> 8);               /* st_ino */
    s[10] = (u8)(ino >> 16); s[11] = (u8)(ino >> 24);
    s[12] = (u8)(ino >> 32); s[13] = (u8)(ino >> 40);
    s[16] = 1; s[17] = 0; s[18] = 0; s[19] = 0;          /* st_nlink = 1 */
    s[24] = (u8)mode; s[25] = (u8)(mode >> 8);           /* st_mode */
    s[48] = (u8)size; s[49] = (u8)(size >> 8);           /* st_size */
    s[50] = (u8)(size >> 16); s[51] = (u8)(size >> 24);
    s[56] = 0; s[57] = 0x10;                             /* st_blksize = 4096 */
    u32 blocks = (size + 511) / 512 * 8;
    s[64] = (u8)blocks; s[65] = (u8)(blocks >> 8);       /* st_blocks */
    s[66] = (u8)(blocks >> 16); s[67] = (u8)(blocks >> 24);
}

long vfs_fstat(int fd, void *st) {
    struct file *f = fd_get(fd);
    if (!f) return -9;
    if (f->type == F_CONSOLE) { fill_stat((u8 *)st, 0, 1, 0, 0); return 0; }
    if (f->type == F_RAW) {
        fill_stat((u8 *)st, f->size, 0, (u64)f->lba, 0);
        return 0;
    }
    /* v1.25：MFS 记录区分文件/目录 */
    u32 size = 0;
    int type = 1;
    if (mfs_vstat((int)f->ino, &size, &type)) return -9;
    fill_stat((u8 *)st, size, 0, (u64)f->ino + 100000, type == 2);
    return 0;
}

/* ---- fstatat：glibc 的 stat() 走这里（dirfd = AT_FDCWD = -100）----
 * 只支持按路径查（目录 fd 当相对基准还没做，用不上）。
 * v1.20：裸盘登记表里的路径也能查。 */
long vfs_fstatat(int dirfd, const char *path, void *st) {
    (void)dirfd;
    int ridx = rawfile_lookup(path);
    if (ridx >= 0) {
        fill_stat((u8 *)st, rawfile_size(rawtab[ridx].lba), 0,
                  (u64)rawtab[ridx].lba, 0);
        return 0;
    }
    int ino = mfs_vfs_lookup(path);
    if (ino < 0) return -2;                  /* -ENOENT */
    u32 size = 0;
    int type = 1;
    if (mfs_vstat(ino, &size, &type)) return -2;
    fill_stat((u8 *)st, size, 0, (u64)ino + 100000, type == 2);
    return 0;
}

/* ---- v1.25：目录遍历（getdents64 底座）----
 * musl/glibc 的 readdir 底下就是 getdents64：内核把目录项填进
 * 用户缓冲，每条是 struct linux_dirent64：
 *   { u64 d_ino; i64 d_off; u16 d_reclen; u8 d_type; char d_name[]; }
 * d_type：DT_REG=8、DT_DIR=4。fd 的读写指针（f->pos）当目录游标，
 * 每发一条 +32（MFS 目录项定长 32 字节，与目录文件大小同口径）。
 * 返回填了多少字节；0 = 目录读完（readdir 据此返回 NULL）。 */
long vfs_getdents64(int fd, void *dirp, u32 count) {
    struct file *f = fd_get(fd);
    if (!f) return -9;
    if (f->type != F_MFS) return -9;         /* 只有 MFS 有目录 */
    u32 size = 0;
    int type = 1;
    if (mfs_vstat((int)f->ino, &size, &type) || type != 2)
        return -20;                          /* -ENOTDIR */
    u32 put = 0;
    int idx = (int)(f->pos / 32);            /* 目录项定长，游标换算成序号 */
    char name[32];
    u32 ent_ino;
    for (;;) {
        int r = mfs_vreaddir((int)f->ino, idx, name, &ent_ino);
        if (r < 0) return -5;                /* -EIO */
        if (r == 0) break;                   /* 目录读完 */
        u32 nl = 0;
        while (name[nl]) nl++;
        u32 reclen = (19 + nl + 1 + 7) & ~7u;   /* d_name 前共 19 字节，按 8 对齐 */
        if (put + reclen > count) break;        /* 缓冲装不下就停（下次接着来） */
        u8 *rec = (u8 *)dirp + put;
        u64 dino = (u64)ent_ino + 100000;       /* 与 fstat 同一套号码 */
        for (int k = 0; k < 8; k++) rec[k] = (u8)(dino >> (8 * k));      /* d_ino */
        u64 doff = (u64)((idx + 1) * 32);
        for (int k = 0; k < 8; k++) rec[8 + k] = (u8)(doff >> (8 * k));  /* d_off */
        rec[16] = (u8)reclen; rec[17] = (u8)(reclen >> 8);               /* d_reclen */
        /* d_type：问一下 inode 是文件还是目录 */
        u32 esz = 0;
        int ety = 1;
        rec[18] = (mfs_vstat((int)ent_ino, &esz, &ety) == 0 && ety == 2) ? 4 : 8;
        for (u32 k = 0; k <= nl; k++) rec[19 + k] = (u8)name[k];         /* d_name */
        put += reclen;
        idx++;
        f->pos += 32;
    }
    return (long)put;
}

/* ---- v1.25：文件操作补齐（mkdir/rmdir/unlink/rename）----
 * 全部翻到 MFS；返回值统一成负 errno（-1 映射成 -EPERM，
 * 让 glibc 的 perror 有个说得过去的说法）。 */
long vfs_mkdir(const char *path) {
    int r = mfs_mkdir(path);
    if (r == 0) return 0;
    if (r == -2) return -17;                 /* -EEXIST */
    if (r == -3) return -6;                  /* -ENXIO（inode 用完，凑合） */
    return -1;
}

long vfs_rmdir(const char *path) {
    /* mfs_rm 对目录本来就要求为空（-3 = 非空），正合 rmdir 语义 */
    int ino = mfs_vfs_lookup(path);
    if (ino < 0) return -2;
    u32 size = 0;
    int type = 1;
    if (mfs_vstat(ino, &size, &type)) return -2;
    if (type != 2) return -20;               /* -ENOTDIR：rmdir 只删目录 */
    int r = mfs_rm(path);
    if (r == 0) return 0;
    if (r == -3) return -39;                 /* -ENOTEMPTY */
    if (r == -2) return -1;
    return -1;
}

long vfs_unlink(const char *path) {
    int ino = mfs_vfs_lookup(path);
    if (ino < 0) return -2;
    u32 size = 0;
    int type = 1;
    if (mfs_vstat(ino, &size, &type)) return -2;
    if (type == 2) return -21;               /* -EISDIR：unlink 不删目录 */
    int r = mfs_rm(path);
    return (r == 0) ? 0 : -1;
}

long vfs_rename(const char *oldp, const char *newp) {
    int r = mfs_vrename(oldp, newp);
    if (r == 0) return 0;
    if (r == -2) return -2;                  /* -ENOENT */
    if (r == -3) return -17;                 /* -EEXIST */
    return -1;
}

/* ---- v1.20：定偏移读（pread64 底座）----
 * 与 vfs_read 的区别：不动 fd 的读写指针。ld.so 映射动态库时
 * 靠它按偏移取文件内容，fd 指针保持原位。 */
long vfs_pread(int fd, void *buf, u32 n, u64 off) {
    struct file *f = fd_get(fd);
    if (!f) return -9;
    if (f->type == F_CONSOLE) return -29;
    if (f->type == F_RAW) {
        if (off >= f->size) return 0;
        if (off + n > f->size) n = f->size - (u32)off;
        return raw_read(f->lba, off, buf, n);
    }
    return mfs_vread((int)f->ino, (u32)off, buf, n);
}
