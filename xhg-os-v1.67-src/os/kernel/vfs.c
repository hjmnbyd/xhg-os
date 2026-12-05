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
#define F_URANDOM 5             /* v1.40：/dev/urandom（内核 PRNG 供熵，musl 程序读熵源走它） */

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
    { "/plugin.so",                       RAW_PLUGIN_LBA }, /* v1.32：dlopen 演示插件 */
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

    /* v1.40：/dev/urandom——mbedTLS 在 musl 下不用 getrandom
       syscall（它的 getrandom 分支只对 glibc 编译），而是
       fopen("/dev/urandom") 读熵。没有这个设备文件，TLS 程序
       一上来就 ENTROPY source failed。内核侧 xorshift64* 出
       字节，种子 TSC 异或时钟中断计数（教学内核够用，真上
       生产要接硬件熵源）。 */
    if (str_eq(path, "/dev/urandom")) {
        f->used = 1; f->refcnt = 1; f->type = F_URANDOM;
        f->lba = 0; f->size = 0; f->pos = 0;
        p->fds[fd] = f;
        return (long)fd;
    }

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
    if (f->type == F_URANDOM) {              /* v1.40：熵源设备，要多少给多少 */
        static u64 urand_state;
        if (!urand_state) {
            u32 lo, hi;
            asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
            urand_state = ((u64)hi << 32) | lo;
            urand_state ^= (u64)sys_ticks * 0x9E3779B97F4A7C15ULL;
            if (!urand_state) urand_state = 0x5848474F532D3134ULL; /* "XHGOS-14" */
        }
        u8 *dst = (u8 *)buf;
        for (u32 k = 0; k < n; k++) {
            u64 x = urand_state;
            x ^= x >> 12; x ^= x << 25; x ^= x >> 27;   /* xorshift64* */
            urand_state = x;
            dst[k] = (u8)(x * 0x2545F4914F6CDD1DULL >> 56);
        }
        return (long)n;
    }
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
static void fill_stat(u8 *s, u32 size, int console, u64 ino, int isdir) {
    for (int i = 0; i < 144; i++) s[i] = 0;
    /* v1.25：目录给 S_IFDIR(0x4000)，glibc 的 S_ISDIR 才认 */
    u32 mode = console ? (0x2000u | 0620u)
             : isdir   ? (0x4000u | 0755u)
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

#define MFS_T_FILE 1
#define MFS_T_DIR  2

long vfs_fstat(int fd, void *st) {
    struct file *f = fd_get(fd);
    if (!f) return -9;
    if (f->type == F_CONSOLE) { fill_stat((u8 *)st, 0, 1, 0, 0); return 0; }
    if (f->type == F_URANDOM) { fill_stat((u8 *)st, 0, 1, 777, 0); return 0; }  /* v1.40：字符设备 */
    if (f->type == F_RAW) { fill_stat((u8 *)st, f->size, 0, (u64)f->lba, 0); return 0; }
    /* v1.25：MFS 文件/目录都查真实类型和大小（目录以前会拿到 -1 当大小） */
    int type = 0; u32 size = 0;
    mfs_vstat((int)f->ino, &type, &size);
    /* 裸盘文件拿扇区号当 inode 号，MFS 文件拿节点号，保证唯一 */
    fill_stat((u8 *)st, size, 0, (u64)f->ino + 100000, type == MFS_T_DIR);
    return 0;
}

/* ---- fstatat：glibc 的 stat() 走这里（dirfd = AT_FDCWD = -100）----
 * 只支持按路径查（目录 fd 当相对基准还没做，用不上）。
 * v1.20：裸盘登记表里的路径也能查。 */
long vfs_fstatat(int dirfd, const char *path, void *st) {
    (void)dirfd;
    int ridx = rawfile_lookup(path);
    if (ridx >= 0) {
        fill_stat((u8 *)st, rawfile_size(rawtab[ridx].lba), 0, (u64)rawtab[ridx].lba, 0);
        return 0;
    }
    int ino = mfs_vfs_lookup(path);
    if (ino < 0) return -2;                  /* -ENOENT */
    int type = 0; u32 size = 0;
    mfs_vstat(ino, &type, &size);
    fill_stat((u8 *)st, size, 0, (u64)ino + 100000, type == MFS_T_DIR);
    return 0;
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

/* ---- v1.25：目录与文件操作（getdents64/mkdir/rmdir/unlink/rename）----
 * 之前这五个是 -ENOSYS 占位，glibc 程序只能读写不能建删列。
 * 现在全部接到 MFS 上：
 *   getdents64：fd 的 pos 当「目录项槽位号」推进，dirent64 的
 *   d_off 也用槽位号——glibc/musl 的 readdir 靠它续读；
 *   mkdir/rmdir/unlink/rename：各自翻译成 mfs 层对应操作，
 *   错误码翻回 Linux 的正负号约定。 */

#define DT_REG 8
#define DT_DIR 4

long vfs_getdents64(int fd, void *dirp, u32 count) {
    struct file *f = fd_get(fd);
    if (!f) return -9;                        /* -EBADF */
    if (f->type != F_MFS) return -20;         /* -ENOTDIR：只有 MFS 有目录 */
    int type = 0; u32 dsize = 0;
    if (mfs_vstat((int)f->ino, &type, &dsize) || type != MFS_T_DIR) return -20;
    u32 filled = 0;
    for (;;) {
        u32 slot = f->pos;
        char name[29];                        /* NAME_MAX(27)+2 */
        int etype; u32 eino;
        /* v1.28：前两个虚拟槽位补 "." 和 ".."——真 Linux 的
           getdents64 必含这两项（glibc_fs 的 readdir 验收就在查
           它们）。MFS 没有父目录反查接口，".." 的 d_ino 暂用
           本目录 inode（glibc 把 d_ino 当不透明值，无碍）。 */
        if (slot <= 1) {
            name[0] = '.';
            name[1] = 0;
            if (slot == 1) { name[1] = '.'; name[2] = 0; }
            etype = MFS_T_DIR;
            eino = (u32)f->ino;
            slot++;                       /* 虚拟项也要推进槽位，否则死循环 */
        } else {
            u32 rslot = slot - 2;
            int r = mfs_vreaddir((int)f->ino, &rslot, name, &etype, &eino);
            if (r < 0) return filled ? (long)filled : -5;   /* -EIO */
            if (r == 0) break;                    /* 目录读完了 */
            slot = rslot + 2;                 /* 换算回含虚拟项的槽位号 */
        }
        int nlen = 0; while (name[nlen]) nlen++;
        u16 reclen = (u16)((19 + nlen + 1 + 7) & ~7);   /* 头 19 字节 + 名字 + NUL，8 对齐 */
        if (filled + reclen > count) break;   /* 这条放不下：槽位不推进，下次重来 */
        u8 *e = (u8 *)dirp + filled;
        u64 dino = (u64)eino + 100000;        /* 跟 fstat 的 inode 号口径一致 */
        for (int i = 0; i < 8; i++) e[i] = (u8)(dino >> (8 * i));          /* d_ino */
        for (int i = 0; i < 8; i++) e[8 + i] = (u8)((u64)slot >> (8 * i)); /* d_off = 下一槽位 */
        e[16] = (u8)reclen; e[17] = (u8)(reclen >> 8);                     /* d_reclen */
        e[18] = (etype == MFS_T_DIR) ? DT_DIR : DT_REG;                    /* d_type */
        for (int i = 0; i <= nlen; i++) e[19 + i] = (u8)name[i];           /* d_name */
        for (u32 pad = 19 + nlen + 1; pad < reclen; pad++) e[pad] = 0;
        filled += reclen;
        f->pos = slot;                        /* 本条算数了才推进 */
    }
    return (long)filled;                      /* 0 = 读到底（readdir 的 EOF） */
}

long vfs_mkdir(const char *path) {
    int r = mfs_mkdir(path);
    if (r == 0) return 0;
    if (r == -2) return -17;                  /* -EEXIST */
    if (r == -3) return -28;                  /* -ENOSPC：inode 用完 */
    return -2;                                /* -ENOENT：父目录不存在 */
}

long vfs_rmdir(const char *path) {
    int ino = mfs_vfs_lookup(path);
    if (ino < 0) return -2;                   /* -ENOENT */
    int type = 0; u32 sz;
    if (mfs_vstat(ino, &type, &sz) || type != MFS_T_DIR) return -20;   /* -ENOTDIR */
    int r = mfs_rm(path);
    if (r == -2) return -16;                  /* -EBUSY：根目录不让删 */
    if (r == -3) return -39;                  /* -ENOTEMPTY */
    return r == 0 ? 0 : -2;
}

long vfs_unlink(const char *path) {
    if (rawfile_lookup(path) >= 0) return -1; /* -EPERM：裸盘系统文件不让删 */
    int ino = mfs_vfs_lookup(path);
    if (ino < 0) return -2;                   /* -ENOENT */
    int type = 0; u32 sz;
    if (mfs_vstat(ino, &type, &sz) || type == MFS_T_DIR) return -21;   /* -EISDIR */
    int r = mfs_rm(path);
    return r == 0 ? 0 : -2;
}

long vfs_rename(const char *oldp, const char *newp) {
    int r = mfs_rename(oldp, newp);
    if (r == 0) return 0;
    if (r == -2) return -17;                  /* -EEXIST：目标已存在 */
    if (r == -3) return -16;                  /* -EBUSY：根目录不让动 */
    return -2;                                /* -ENOENT */
}

/* ---- v1.67：epoll 用——这个 fd 现在读会不会有货 ----
 * 管道读端：缓冲有数据或已见 EOF 才算就绪；其余 fd（控制台、
 * socket 之外的文件）没有「等」的概念，一律报就绪。socket
 * 不归 vfs 管（fd>=100），epoll 那边自己走 tcp_ready。 */
int vfs_pipe_ready(int fd) {
    struct file *f = fd_get(fd);
    if (!f) return 0;                        /* 空 fd：不就绪 */
    if (f->type != F_PIPE || f->pipe_end != 0) return 1;   /* 非管道读端：恒就绪 */
    struct pipebuf *pb = pipe_of(f);
    return pb->len > 0 || pb->eof;
}
