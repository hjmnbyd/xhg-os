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
#include <stdarg.h>

#define NFILE 512               /* 全局文件池大小（v1.83：24 不够火狐 XPCOM 持有的库句柄，EMFILE） */
#define F_CONSOLE 1
#define F_MFS     2
#define F_RAW     3             /* v1.20：裸盘大文件（ld.so / libc.so.6，整块放扇区里） */
#define F_PIPE    4             /* v1.22：管道（读端/写端两条记录共用一个缓冲） */
#define F_URANDOM 5             /* v1.40：/dev/urandom（内核 PRNG 供熵，musl 程序读熵源走它） */
#define F_PROC    6             /* v1.70：procfs 伪文件（/proc/...，内容内核现生成） */
#define F_MEMFD   7             /* v1.75：memfd 匿名内存文件（火狐 WebRender shm 路径） */
#define F_INOTI   8             /* v1.75：inotify 监听 fd（GLib GFileMonitor 敲门砖） */
#define F_FB      9             /* v1.76：/dev/fb0 帧缓冲设备（links 图形模式直连 fbdev） */
#define F_NULL    10            /* v1.87：/dev/null——读=EOF，写=丢掉。GLib gspawn
                                   开它垫 stdin（gspawn.c safe_open("/dev/null")
                                   后 g_assert(read_null != -1)，e14 实测缺它直接
                                   assertion failed → abort → 火狐 GUI 秒死 */

/* ---- v1.75：memfd 内存池 ----
 * 真内核 memfd 背后是 shmem，跨进程共享靠页缓存。这里从物理
 * 0x7B00000 起划 4MB 专用池：KASLR 窗口顶在 0x7AF8000，128MB
 * 内存顶 0x8000000 之前这段谁都没用——正好给 memfd 安家。
 * stage2 已把前 1GB 铺成 2MB 恒等大页，内核直接解引池地址；
 * 用户态共享映射由 vm_user_remap_phys 把用户页的 PTE 指到池
 * 物理页（USER|RW），fd 读写和 mmap 读写看到的是同一份字节。
 * 池按 bump 分配不回收（教学内核，demo 量级够用），单个上限 1MB。 */
#define MEMFD_POOL   0x7B00000ULL
#define MEMFD_POOL_END 0x7F00000ULL
#define MEMFD_MAXSZ  0x100000ULL   /* 单个 1MB */
static u64 memfd_pool_cur = MEMFD_POOL;

/* ============================================================
 * v1.70 — procfs 伪文件系统
 * 真程序的敲门砖：大量程序的启动流程第一步就是读 /proc——
 * busybox ps 靠 /proc/<pid>/stat 点名，free 靠 /proc/meminfo，
 * 报时器靠 /proc/uptime。MFS 里没有这些文件，就在 VFS 里
 * 隔空造一批「假文件」：open 认路径、read 现场生成内容、
 * getdents64 能列目录。节点编号方案：
 *   0        /proc 根（目录）
 *   1..7     静态文件（cpuinfo/meminfo/uptime/version…）
 *   pid*16+0 <pid> 目录；+1 cmdline；+2 stat；+3 status
 *   pid*16+4 fd 目录；+5..+15 fd/<n>（readlink 用）
 * ============================================================ */
#define PF_ROOT    0
#define PF_CPUINFO 1
#define PF_MEMINFO 2
#define PF_UPTIME  3
#define PF_VERSION 4

/* ---- v1.70：procfs 的两块垫脚石 ----
 * str_eq：procfs 块在文件前部就要用（定义在后面，这里补原型）。
 * snprintf_mini：内核 printf 只会往屏幕打，procfs 要往缓冲区
 * 生成内容，自己带一个够用版（%d %u %x %s %c %% 和 %0Nds 零填充）。 */
static int str_eq(const char *a, const char *b);

static u32 snp_u(char *dst, u32 v, int width, char pad) {
    char tmp[12];
    int n = 0;
    do { tmp[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n < width && width < 12) tmp[n++] = pad;
    for (int i = 0; i < n; i++) dst[i] = tmp[n - 1 - i];
    return (u32)n;
}

static u32 snprintf_mini(char *buf, u32 cap, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    u32 n = 0;
    for (; *fmt && n < cap - 1; fmt++) {
        if (*fmt != '%') { buf[n++] = *fmt; continue; }
        fmt++;
        int width = 0; char pad = ' ';
        if (*fmt == '0') { pad = '0'; fmt++; }
        while (*fmt >= '0' && *fmt <= '9') { width = width * 10 + (*fmt - '0'); fmt++; }
        char tmp[24];
        u32 tn = 0;
        int is_str = 0;
        if (*fmt == 'd') {
            int v = va_arg(ap, int);
            u32 uv = (u32)v;
            if (v < 0) { tmp[tn++] = '-'; uv = (u32)(-v); }
            tn += snp_u(tmp + tn, uv, (v < 0 && pad == '0') ? (width > 0 ? width - 1 : 0) : width, pad);
        } else if (*fmt == 'u') {
            tn = snp_u(tmp, va_arg(ap, u32), width, pad);
        } else if (*fmt == 'x') {
            u32 v = va_arg(ap, u32);
            int started = 0;
            for (int sh = 28; sh >= 0; sh -= 4) {
                int d = (v >> sh) & 0xF;
                if (d || started || sh == 0) {
                    tmp[tn++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
                    started = 1;
                }
            }
        } else if (*fmt == 's') {
            is_str = 1;                          /* 字符串直拷进目标缓冲，不过 tmp（防溢出） */
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            while (*s && n < cap - 1) buf[n++] = *s++;
        } else if (*fmt == 'c') {
            tmp[tn++] = (char)va_arg(ap, int);
        } else if (*fmt == '%') {
            tmp[tn++] = '%';
        } else {
            tmp[tn++] = '%';
            if (*fmt) tmp[tn++] = *fmt;
        }
        if (!is_str)
            for (u32 i = 0; i < tn && n < cap - 1; i++) buf[n++] = tmp[i];
    }
    va_end(ap);
    buf[n] = 0;
    return n;
}

static int pf_str2u(const char *s, int *out) {
    int v = 0, n = 0;
    while (s[n] >= '0' && s[n] <= '9') { v = v * 10 + (s[n] - '0'); n++; }
    if (!n || s[n]) return 0;
    *out = v;
    return 1;
}

/* 路径 → 节点号；不是 procfs 路径回 -1 */
int procfs_node(const char *path) {
    if (!path) return -1;
    /* 精确匹配 "/proc" 或 "/proc/" 开头 */
    if (!(path[0] == '/' && path[1] == 'p' && path[2] == 'r' &&
          path[3] == 'o' && path[4] == 'c' &&
          (path[5] == 0 || path[5] == '/')))
        return -1;
    if (!path[5]) return PF_ROOT;
    const char *p = path + 6;
    char comp[24];
    int i = 0;
    for (; p[i] && p[i] != '/' && i < 23; i++) comp[i] = p[i];
    comp[i] = 0;
    const char *rest = p[i] ? p + i + 1 : p + i;

    int pid = -1;
    if (comp[0] >= '0' && comp[0] <= '9') {
        if (!pf_str2u(comp, &pid)) return -1;
    } else if (comp[0] == 's' && comp[1] == 'e' && comp[2] == 'l' && comp[3] == 'f' && !comp[4]) {
        struct proc *cp = (struct proc *)proc_cur();
        pid = cp ? cp->pid : 42;
    } else if (comp[0] == 'c' && str_eq(comp, "cpuinfo"))  return PF_CPUINFO;
    else if (str_eq(comp, "meminfo")) return PF_MEMINFO;
    else if (str_eq(comp, "uptime"))  return PF_UPTIME;
    else if (str_eq(comp, "version")) return PF_VERSION;
    else return -1;

    if (!*rest) return pid * 128 + 0;            /* /proc/<pid>/ 本身 */
    if (str_eq(rest, "cmdline")) return pid * 128 + 1;
    if (str_eq(rest, "stat"))    return pid * 128 + 2;
    if (str_eq(rest, "status"))  return pid * 128 + 3;
    if (str_eq(rest, "fd"))      return pid * 128 + 4;
    if (str_eq(rest, "exe"))     return pid * 128 + 16;   /* v1.82：readlink 用 */
    if (rest[0] == 'f' && rest[1] == 'd' && rest[2] == '/') {
        int fd;
        /* v1.83：编码 pid*32 时 fd 节点只够 0~10，NOFILE 扩到 256 后
           改 pid*128、fd 节点从 kind 32 起（fd 0~95）。 */
        if (pf_str2u(rest + 3, &fd) && fd >= 0 && fd < 96)
            return pid * 128 + 32 + fd;
    }
    return -1;
}

int procfs_is_dir(int node) {
    return node == PF_ROOT || (node >= 32 && (node % 128) == 0) ||
           (node >= 32 && (node % 128) == 4);
}

/* 静态/动态文件节点内容生成（返回长度） */
u32 procfs_fill(int node, char *buf, u32 cap) {
    if (node == PF_CPUINFO) {
        u32 n = 0;
        const char *vendor = "GenuineIntel";
        for (int cpu = 0; cpu < 2; cpu++) {
            n += (u32)snprintf_mini(buf + n, cap - n,
                "processor\t: %d\nvendor_id\t: %s\ncpu family\t: 6\n"
                "model name\t: QEMU Virtual CPU version 8.2.2\n"
                "cache size\t: 4096 KB\nflags\t\t: fpu msr sse sse2\n\n",
                cpu, vendor);
            if (n >= cap) break;
        }
        return n < cap ? n : cap - 1;
    }
    if (node == PF_MEMINFO) {
        u32 total = 0, used = 0, free_ = 0;
        mem_stats(&total, &used, &free_);        /* 单位 KB */
        return (u32)snprintf_mini(buf, cap,
            "MemTotal:       %d kB\nMemFree:        %d kB\n"
            "MemUsed:        %d kB\nSwapTotal:         0 kB\n"
            "SwapFree:          0 kB\n", total, free_, used);
    }
    if (node == PF_UPTIME) {
        /* sys_ticks = 10ms 一拍 */
        return (u32)snprintf_mini(buf, cap, "%d.%02d 0.00\n",
            sys_ticks / 100, sys_ticks % 100);
    }
    if (node == PF_VERSION)
        return (u32)snprintf_mini(buf, cap,
            "XHG OS version 5.10.0-minios (build @2026)\n");

    if (node >= 32) {
        int pid = node / 128, kind = node % 128;
        if (kind == 1) {                         /* cmdline：argv 按 NUL 连排 */
            u32 n = 0;
            if (linux_argc > 0) {
                for (int a = 0; a < linux_argc && a < 8; a++) {
                    const char *s = linux_argv[a];
                    if (!s) s = "";
                    while (*s && n < cap - 1) buf[n++] = *s++;
                    if (n < cap - 1) buf[n++] = 0;
                }
            } else {
                for (const char *s = "minios-prog"; *s && n < cap - 1; s++) buf[n++] = *s;
                buf[n++] = 0;
            }
            return n;
        }
        if (kind == 2) {                         /* stat：ps 点名的那张表 */
            struct proc *p = proc_by_pid(pid);
            const char *comm = "minios";
            const char *state = p ? (p->state == P_ZOMBIE ? "Z" : "R") : "?";
            if (linux_argc > 0 && linux_argv[0]) comm = linux_argv[0];
            return (u32)snprintf_mini(buf, cap,
                "%d (%s) %s %d 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n",
                pid, comm, state, p ? p->parent_pid : 0);
        }
        if (kind == 3) {                         /* status：键值对版 */
            struct proc *p = proc_by_pid(pid);
            return (u32)snprintf_mini(buf, cap,
                "Name:\tminios\nState:\t%s\nPid:\t%d\nPPid:\t%d\nUid:\t%d\t%d\t%d\t%d\n"
                "Gid:\t%d\t%d\t%d\t%d\nThreads:\t1\n",
                p ? (p->state == P_ZOMBIE ? "Z (zombie)" : "R (running)") : "?",
                pid, p ? p->parent_pid : 0,
                user_current_uid(), user_current_uid(), user_current_uid(), user_current_uid(),
                user_current_uid(), user_current_uid(), user_current_uid(), user_current_uid());
        }
    }
    return 0;
}

/* 目录逐项读：*poff 当槽位号推进，返回 1=取到，0=读完 */
int procfs_getdents(int node, u32 *poff, char *out_name, int *out_type) {
    static const char *root_names[] = { "cpuinfo", "meminfo", "uptime", "version" };
    static const char *pid_names[]  = { "cmdline", "stat", "status", "fd", "exe" };
    if (node == PF_ROOT) {
        u32 slot = *poff;
        if (slot < 4) {
            int i = 0;
            for (; root_names[slot][i]; i++) out_name[i] = root_names[slot][i];
            out_name[i] = 0;
            *out_type = 2;                       /* 目录 */
            (*poff)++;
            return 1;
        }
        int pid = proc_pid_after(0);
        int skip = (int)slot - 4;
        while (skip-- > 0 && pid) pid = proc_pid_after(pid);
        if (!pid) return 0;
        out_name[0] = '0' + pid / 100; out_name[1] = '0' + (pid / 10) % 10;
        out_name[2] = '0' + pid % 10;  out_name[3] = 0;
        if (pid >= 1000) { out_name[0] = '9'; out_name[1] = '9'; out_name[2] = '9'; }
        *out_type = 2;
        (*poff)++;
        return 1;
    }
    if (node >= 32) {
        int kind = node % 128, pid = node / 128;
        if (kind == 0) {                         /* <pid>/ 子项 */
            u32 slot = *poff;
            if (slot >= 5) return 0;
            int i = 0;
            for (; pid_names[slot][i]; i++) out_name[i] = pid_names[slot][i];
            out_name[i] = 0;
            *out_type = (slot == 3) ? 2 : 1;
            (*poff)++;
            return 1;
        }
        if (kind == 4) {                         /* fd/ 列打开的 fd */
            struct proc *p = proc_by_pid(pid);
            if (!p) return 0;
            u32 slot = *poff;
            while (slot < NOFILE && !p->fds[slot]) slot++;
            if (slot >= NOFILE) return 0;
            int n = 0;
            if (slot >= 100) { out_name[n++] = '0' + slot / 100; }
            if (slot >= 10)  { out_name[n++] = '0' + (slot / 10) % 10; }
            out_name[n++] = '0' + slot % 10;
            out_name[n] = 0;
            *out_type = 1;                       /* 链接 */
            *poff = slot + 1;
            return 1;
        }
    }
    return 0;
}

/* ---- v1.22：管道缓冲池 ----
 * pipe() 发一个环形缓冲，读端/写端各领一条文件记录指着它。
 * eof：写端记录全部关闭后置 1——读端读到「空 + eof」就是 EOF。
 * nreaders/nwriters：两端各自的记录引用数（fork 会 +1），全零
 * 才回收槽位。 */
#define PIPESZ 512
#define NPIPE  128              /* v1.89：4 不够火狐 GTK 初始化（glib 先开满 4 条，
                                    nsAppShell 的自唤醒管道再要就 EMFILE，MOZ 断言崩） */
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

/* ---- v1.72：系统级 glibc 运行时——按库名认领 ----
 * 动态库散在 /lib/x86_64-linux-gnu、/lib64 等目录，ld.so 按自己的
 * 搜索路径逐个试完整路径（默认目录 → LD_LIBRARY_PATH → cache）。
 * 与其穷举「目录 × 库名」，不如按文件名认领：只要 open 的路径在
 * /lib/ 或 /lib64/ 下、文件名命中下表，就落到对应裸盘扇区。
 * 这样 ld.so 的默认搜索路径、LD_LIBRARY_PATH 甚至 ld.so.cache
 * 全都天然成立——任何 /lib 下的路径都能找到库，无需 cache 文件。 */
struct libfile { const char *name; u32 lba; };
static const struct libfile libtab[] = {
    { "ld-linux-x86-64.so.2", RAW_LD_LBA },
    { "libc.so.6",            RAW_LIBC_LBA },
    { "libm.so.6",            RAW_LIBM_LBA },
    { "libgcc_s.so.1",        RAW_LIBGCC_LBA },
    { "libpthread.so.0",      RAW_LIBPTHREAD_LBA },
    { "libdl.so.2",           RAW_LIBDL_LBA },
    { "librt.so.1",           RAW_LIBRT_LBA },
};
#define NLIB (int)(sizeof(libtab) / sizeof(libtab[0]))

static int str_eq(const char *a, const char *b) {
    for (int i = 0; a[i] || b[i]; i++)
        if (a[i] != b[i]) return 0;
    return 1;
}

/* ---- v1.70：路径是不是 /proc 下的（含 "/proc" 本身）----
 * procfs_node 的 -1 分不清「不是 procfs 路径」和「procfs 里没这个
 * 文件」，open/fstatat 先用这个分流：前者落 MFS，后者直接 ENOENT。 */
static int path_is_proc(const char *path) {
    return path && path[0] == '/' && path[1] == 'p' && path[2] == 'r' &&
           path[3] == 'o' && path[4] == 'c' &&
           (path[5] == 0 || path[5] == '/');
}

/* ---- v1.70：相对路径 → 绝对路径（按进程 cwd 拼接 + 消 . / ..）----
 * busybox 敲门全用相对路径（ls 不带参数就是 "."），MFS 只认绝对
 * 路径。'/' 开头原样放行；否则 cwd + 段拼接，途中消化 "." 和
 * "x/.."。转换结果放调用者的缓冲里，放不下就放弃转换（原样返回，
 * 上层按 ENOENT 报错，不会写坏内存）。 */
static const char *path_abs(const char *path, char *buf, u32 sz) {
    static char tmp[160];
    if (!path || !path[0]) return path;
    u32 n = 0;
    if (path[0] != '/') {
        struct proc *p = (struct proc *)proc_cur();
        const char *cwd = proc_cwd_get(p);
        if (cwd) while (*cwd && n < sizeof(tmp) - 2) tmp[n++] = *cwd++;
        if (n == 0 || tmp[n - 1] != '/') tmp[n++] = '/';
    } else {
        tmp[n++] = '/';
    }
    const char *segs[24];
    u8 seglen[24];
    int nseg = 0;
    const char *s = path;
    while (*s) {
        while (*s == '/') s++;
        if (!*s) break;
        const char *st = s;
        while (*s && *s != '/') s++;
        int len = (int)(s - st);
        if (len == 1 && st[0] == '.') continue;                       /* "." */
        if (len == 2 && st[0] == '.' && st[1] == '.') {               /* ".." */
            if (nseg) nseg--;
            continue;
        }
        if (nseg < 24) { segs[nseg] = st; seglen[nseg] = (u8)len; nseg++; }
    }
    for (int i = 0; i < nseg && n < sizeof(tmp) - 2; i++) {
        for (int j = 0; j < seglen[i]; j++) tmp[n++] = segs[i][j];
        tmp[n++] = '/';
    }
    if (n > 1 && tmp[n - 1] == '/') n--;      /* 去尾斜杠（根 "/" 除外） */
    tmp[n] = 0;
    if (n >= sz) return path;
    for (u32 i = 0; i <= n; i++) buf[i] = tmp[i];
    return buf;
}

/* ---- v1.72：路径 → 裸盘 LBA。先查精确路径表（rawtab），再对
 * /lib、/lib64 下的路径按文件名兜底（libtab）。找不到返回 0
 * （0 号扇区永不做文件，安全哨兵）。 ---- */
static u32 rawfile_lba(const char *path) {
    for (int i = 0; i < NRAW; i++)
        if (str_eq(path, rawtab[i].path)) return rawtab[i].lba;
    /* /lib/... 或 /lib64/...：取最后一段文件名，查库名表 */
    if (path[0] == '/' && path[1] == 'l' && path[2] == 'i' && path[3] == 'b' &&
        (path[4] == '/' || (path[4] == '6' && path[5] == '4' && path[6] == '/'))) {
        const char *base = path;
        for (const char *s = path; *s; s++)
            if (*s == '/') base = s + 1;
        for (int i = 0; i < NLIB; i++)
            if (str_eq(base, libtab[i].name)) return libtab[i].lba;
    }
    return 0;
}

static int rawfile_lookup(const char *path) {
    return rawfile_lba(path) ? 0 : -1;
}

/* ---- v1.81：/lib、/lib64、/usr/lib 下的库路径按文件名兜底到 ffstore ----
 * firefox 全套库都在 disk3 火狐仓（lib/ 前缀或顶层），而 ld.so 的
 * 默认搜索路径是 /lib/x86_64-linux-gnu、/usr/lib/x86_64-linux-gnu、
 * /lib、/usr/lib——按「最后一段文件名」去仓里认领（先 lib/ 后顶层），
 * 默认搜索路径、LD_LIBRARY_PATH 全都天然成立。主盘 libtab 优先
 * （libc 等走主盘），miss 才落到这里。 */
static struct ff_ent *ff_lib_fallback(const char *path) {
    int is_lib = path[0] == '/' && path[1] == 'l' && path[2] == 'i' &&
                 path[3] == 'b' &&
                 (path[4] == '/' || (path[4] == '6' && path[5] == '4' && path[6] == '/'));
    int is_usrlib = path[0] == '/' && path[1] == 'u' && path[2] == 's' &&
                    path[3] == 'r' && path[4] == '/' && path[5] == 'l' &&
                    path[6] == 'i' && path[7] == 'b' &&
                    (path[8] == '/' || (path[8] == '6' && path[9] == '4' && path[10] == '/'));
    if (!is_lib && !is_usrlib) return 0;
    const char *base = path;
    for (const char *s = path; *s; s++)
        if (*s == '/') base = s + 1;
    if (!base[0]) return 0;
    static char cand[128];
    int n = 0;
    for (const char *s = "/ffx/lib/"; *s; s++) cand[n++] = *s;
    for (const char *s = base; *s && n < 126; s++) cand[n++] = *s;
    cand[n] = 0;
    struct ff_ent *e = ffstore_lookup(cand);
    if (e) return e;
    n = 0;
    for (const char *s = "/ffx/"; *s; s++) cand[n++] = *s;
    for (const char *s = base; *s && n < 126; s++) cand[n++] = *s;
    cand[n] = 0;
    return ffstore_lookup(cand);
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
    u8 disk;                    /* v1.79：0=主通道主盘 1=主通道从盘 2=副通道主盘(ffstore) */
    int pipe_id;                /* v1.22：管道槽号（F_PIPE 用） */
    int pipe_end;               /* v1.22：0=读端 1=写端 */
    u64 memfd_base;             /* v1.75：memfd 池物理基址（0=未定长） */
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
        else if (child->fds[i] && child->fds[i]->type == F_FB)
            child->fds[i]->refcnt++;     /* v1.77：fb 记录父子共享，引用各记各的 */
    }
}

/* ---- 退出：MFS/管道/fb 记录引用数 -1，归零释放 ---- */
void vfs_proc_exit(struct proc *p) {
    for (int i = 0; i < NOFILE; i++) {
        struct file *f = p->fds[i];
        if (f && f->type == F_MFS && --f->refcnt <= 0) {
            f->used = 0;
            f->refcnt = 0;
        }
        if (f && f->type == F_PIPE) pipe_release(f);
        if (f && f->type == F_FB && --f->refcnt <= 0) {
            f->used = 0;                 /* v1.77：握 fb 的进程全退场才解除心跳静音 */
            f->refcnt = 0;
            hb_set_quiet(0);
        }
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
    else if (f->type == F_FB) f->refcnt++;   /* v1.77：dup 出的分身也占一份 fb 引用 */
    return newfd;
}

/* ---- open：不存在看 O_CREAT，O_TRUNC 清空，O_APPEND 定位到尾 ----
 * v1.20：先查裸盘登记表（ld.so/libc.so.6），再走 MFS。 */
long vfs_open(const char *path, int flags) {
    char pbuf[160];
    path = path_abs(path, pbuf, sizeof(pbuf));       /* v1.70：相对路径先转绝对 */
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

    /* v1.70：procfs——/proc 下的路径隔空造文件。节点不存在直接
       ENOENT，绝不能掉进下面的 MFS 分支把 "/proc/xxx" 当真文件建。 */
    if (path_is_proc(path)) {
        int node = procfs_node(path);
        if (node < 0) return -2;
        f->used = 1; f->refcnt = 1; f->type = F_PROC;
        f->lba = (u32)node; f->ino = 0; f->size = 0; f->pos = 0;
        p->fds[fd] = f;
        return (long)fd;
    }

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

    /* v1.76：/dev/fb0——帧缓冲设备。links 图形模式 open 它拿
       fd，ioctl 问分辨率/行距，mmap 把显存映射进用户区直写。
       这里只登记类型，真正的物理地址在 vfs_fb_info 里给。 */
    if (str_eq(path, "/dev/fb0")) {
        f->used = 1; f->refcnt = 1; f->type = F_FB;
        f->lba = 0; f->size = 0; f->pos = 0;
        p->fds[fd] = f;
        hb_set_quiet(1);             /* v1.77：图形程序上屏，心跳闭嘴别打花画面 */
        return (long)fd;
    }

    /* v1.87：/dev/null——GLib gspawn 要开它垫子进程 stdin，
       open 失败直接 g_assert 烧掉整个进程（e14 实测）。读=EOF，写=丢弃。 */
    if (str_eq(path, "/dev/null")) {
        f->used = 1; f->refcnt = 1; f->type = F_NULL;
        f->lba = 0; f->size = 0; f->pos = 0;
        p->fds[fd] = f;
        return (long)fd;
    }

    u32 rlba = rawfile_lba(path);
    if (rlba) {                              /* v1.20：裸盘大文件（v1.72 起含 /lib 按库名认领） */
        f->used = 1; f->refcnt = 1; f->type = F_RAW;
        f->lba = rlba;
        f->size = rawfile_size(f->lba);
        f->disk = 0;
        f->pos = (flags & O_APPEND) ? f->size : 0;
        p->fds[fd] = f;
        return (long)fd;
    }

    /* v1.79：/ffx/ 火狐文件仓（disk3 副通道主盘，表驱动） */
    {
        struct ff_ent *e = ffstore_lookup(path);
        if (!e) e = ff_lib_fallback(path);   /* v1.81：/lib 系路径按库名兜底 */
        if (e) {
            f->used = 1; f->refcnt = 1; f->type = F_RAW;
            f->lba = e->lba;
            f->size = e->size;
            f->disk = 2;
            f->pos = (flags & O_APPEND) ? f->size : 0;
            p->fds[fd] = f;
            return (long)fd;
        }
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
    if (f->type == F_FB) {           /* v1.77：fb 记录引用归零（fork/dup 各占一份）才解除心跳静音 */
        if (--f->refcnt <= 0) {
            f->used = 0;
            f->refcnt = 0;
            hb_set_quiet(0);
        }
        return 0;
    }
    if (f->type == F_PIPE) { pipe_release(f); return 0; }
    if (f->type == F_MEMFD || f->type == F_INOTI) {  /* v1.75：记录还池，池内存不回收 */
        f->used = 0; f->refcnt = 0; return 0;
    }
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
    if (f->type == F_INOTI) return -11;      /* v1.75：没事件可读，按 EAGAIN 办 */
    if (f->type == F_MEMFD) {                /* v1.75：memfd 读 = 从池内存拷 */
        if (f->pos >= f->size) return 0;
        u32 got = f->size - f->pos;
        if (got > n) got = n;
        u8 *src = (u8 *)f->memfd_base + f->pos;
        for (u32 k = 0; k < got; k++) ((u8 *)buf)[k] = src[k];
        f->pos += got;
        return (long)got;
    }
    if (f->type == F_PROC) {                 /* v1.70：procfs 内容现场生成 */
        static u8 pbounce[2048];
        u32 len = procfs_fill((int)f->lba, (char *)pbounce, sizeof(pbounce));
        if (f->pos >= len) return 0;         /* 读过了 = EOF */
        u32 got = len - f->pos;
        if (got > n) got = n;
        for (u32 k = 0; k < got; k++) ((u8 *)buf)[k] = pbounce[f->pos + k];
        f->pos += got;
        return (long)got;
    }
    if (f->type == F_NULL) return 0;         /* v1.87：/dev/null 读 = EOF */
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
        long r;
        if (f->disk == 2)
            r = ffstore_read(f->lba, f->pos, buf, n);   /* v1.79：disk3 火狐仓 */
        else
            r = raw_read(f->lba, f->pos, buf, n);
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
    if (f->type == F_NULL) return (long)n;   /* v1.87：/dev/null 写 = 黑洞吞掉 */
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
    if (f->type == F_PROC) return -1;        /* v1.70：/proc 只读，写回 EPERM */
    if (f->type == F_INOTI) return -9;       /* v1.75：监听 fd 不收写 */
    if (f->type == F_MEMFD) {                /* v1.75：memfd 写 = 往池内存拷，顺带长尺寸 */
        if (!f->memfd_base) return -9;       /* 没 ftruncate 过：没地盘 */
        if (f->pos + n > f->size) {
            if (f->pos + n > MEMFD_MAXSZ) return -12;
            f->size = f->pos + (u32)n;
        }
        u8 *dst = (u8 *)f->memfd_base + f->pos;
        for (u32 k = 0; k < n; k++) dst[k] = ((const u8 *)buf)[k];
        f->pos += n;
        return (long)n;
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
    if (f->type == F_NULL) return 0;         /* v1.87：/dev/null 指针恒 0 */
    long size;
    if (f->type == F_PROC) {                 /* v1.70：大小 = 现场生成的内容长 */
        static u8 lbounce[2048];
        size = (long)procfs_fill((int)f->lba, (char *)lbounce, sizeof(lbounce));
    } else if (f->type == F_MEMFD) {         /* v1.75：memfd 大小 = ftruncate 记的账 */
        size = (long)f->size;
    } else {
        size = (f->type == F_RAW) ? (long)f->size : (long)mfs_vsize((int)f->ino);
    }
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
    if (f->type == F_NULL)    { fill_stat((u8 *)st, 0, 1, 3, 0);   return 0; }  /* v1.87：/dev/null 字符设备 */
    if (f->type == F_PROC) {                 /* v1.70：procfs——目录给目录态，文件给内容长 */
        static u8 sbounce[2048];
        u32 len = procfs_fill((int)f->lba, (char *)sbounce, sizeof(sbounce));
        fill_stat((u8 *)st, len, 0, (u64)f->lba + 200000, procfs_is_dir((int)f->lba));
        return 0;
    }
    if (f->type == F_RAW) { fill_stat((u8 *)st, f->size, 0, (u64)f->lba, 0); return 0; }
    if (f->type == F_MEMFD) { fill_stat((u8 *)st, f->size, 0, (u64)f->lba + 300000, 0); return 0; }  /* v1.75 */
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
    char pbuf[160];
    path = path_abs(path, pbuf, sizeof(pbuf));       /* v1.70：相对路径先转绝对 */
    if (path_is_proc(path)) {                /* v1.70：procfs 节点按需生成 */
        int node = procfs_node(path);
        if (node < 0) return -2;
        static u8 abounce[2048];
        u32 len = procfs_fill(node, (char *)abounce, sizeof(abounce));
        fill_stat((u8 *)st, len, 0, (u64)node + 200000, procfs_is_dir(node));
        return 0;
    }
    u32 rlba = rawfile_lba(path);
    if (rlba) {
        fill_stat((u8 *)st, rawfile_size(rlba), 0, (u64)rlba, 0);
        return 0;
    }
    /* v1.79：/ffx/ 火狐仓路径的 stat（ld.so dlopen 前先 stat 库文件） */
    {
        struct ff_ent *e = ffstore_lookup(path);
        if (!e) e = ff_lib_fallback(path);   /* v1.81：/lib 系路径按库名兜底 */
        if (e) {
            fill_stat((u8 *)st, e->size, 0, (u64)e->lba + 400000, 0);
            return 0;
        }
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
        if (f->disk == 2)
            return ffstore_read(f->lba, off, buf, n);   /* v1.79：disk3 火狐仓 */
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
#define DT_LNK 7

long vfs_getdents64(int fd, void *dirp, u32 count) {
    struct file *f = fd_get(fd);
    if (!f) return -9;                        /* -EBADF */
    if (f->type == F_PROC) {                  /* v1.70：/proc 目录逐项现造 */
        int node = (int)f->lba;
        if (!procfs_is_dir(node)) return -20;
        u32 filled = 0;
        for (;;) {
            u32 slot = f->pos;
            char name[24];
            int etype;
            if (!procfs_getdents(node, &slot, name, &etype)) break;
            int nlen = 0; while (name[nlen]) nlen++;
            u16 reclen = (u16)((19 + nlen + 1 + 7) & ~7);
            if (filled + reclen > count) break;
            u8 *e = (u8 *)dirp + filled;
            u64 dino = (u64)node * 16 + slot + 300000;   /* procfs 专用号段，别撞 MFS/裸盘 */
            for (int i = 0; i < 8; i++) e[i] = (u8)(dino >> (8 * i));
            for (int i = 0; i < 8; i++) e[8 + i] = (u8)((u64)slot >> (8 * i));
            e[16] = (u8)reclen; e[17] = (u8)(reclen >> 8);
            e[18] = (u8)(etype == 2 ? DT_DIR : etype == 1 ? DT_LNK : DT_REG);
            for (int i = 0; i <= nlen; i++) e[19 + i] = (u8)name[i];
            for (u32 pad = 19 + nlen + 1; pad < reclen; pad++) e[pad] = 0;
            filled += reclen;
            f->pos = slot;
        }
        return (long)filled;
    }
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
    char pbuf[160];
    path = path_abs(path, pbuf, sizeof(pbuf));       /* v1.70 */
    int r = mfs_mkdir(path);
    if (r == 0) return 0;
    if (r == -2) return -17;                  /* -EEXIST */
    if (r == -3) return -28;                  /* -ENOSPC：inode 用完 */
    return -2;                                /* -ENOENT：父目录不存在 */
}

long vfs_rmdir(const char *path) {
    char pbuf[160];
    path = path_abs(path, pbuf, sizeof(pbuf));       /* v1.70 */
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
    char pbuf[160];
    path = path_abs(path, pbuf, sizeof(pbuf));       /* v1.70 */
    if (path_is_proc(path)) return -1;        /* /proc 不许删 */
    if (rawfile_lookup(path) >= 0) return -1; /* -EPERM：裸盘系统文件不让删 */
    if (ffstore_lookup(path)) return -1;      /* v1.79：/ffx/ 火狐仓只读，不许删 */
    int ino = mfs_vfs_lookup(path);
    if (ino < 0) return -2;                   /* -ENOENT */
    int type = 0; u32 sz;
    if (mfs_vstat(ino, &type, &sz) || type == MFS_T_DIR) return -21;   /* -EISDIR */
    int r = mfs_rm(path);
    return r == 0 ? 0 : -2;
}

long vfs_rename(const char *oldp, const char *newp) {
    char obuf[160], nbuf[160];
    oldp = path_abs(oldp, obuf, sizeof(obuf));       /* v1.70 */
    newp = path_abs(newp, nbuf, sizeof(nbuf));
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
    if (f->type == F_INOTI) return 0;        /* v1.75：inotify 没事件可报，别让 poll 空转 */
    if (f->type != F_PIPE || f->pipe_end != 0) return 1;   /* 非管道读端：恒就绪 */
    struct pipebuf *pb = pipe_of(f);
    return pb->len > 0 || pb->eof;
}

/* ============================================================
 * v1.76 — /dev/fb0 帧缓冲设备（links 图形模式的直通车）
 * links 的 fb 驱动要三样：ioctl 问 fb_var/fb_fix_screeninfo、
 * mmap 显存、fsync 装样子。open 在 vfs_open 里登记 F_FB 类型，
 * 这里把设备参数递给 linuxabi 的 ioctl/mmap 分支：
 *   phys  = VBE stash 里的线性帧缓冲物理地址
 *   w/h   = 1920x1080（gfx_dev_info 的真实像素口径）
 *   pitch = 7680 字节（32bpp 一行）
 *   size  = pitch * h（smem_len 口径）
 * ============================================================ */
int vfs_fb_info(int fd, u32 *phys, u32 *w, u32 *h, u32 *pitch, u32 *size) {
    struct file *f = fd_get(fd);
    if (!f || f->type != F_FB) return -1;
    u32 pw, ph, pp;
    gfx_dev_info(&pw, &ph, &pp);
    if (!pw || !ph) return -1;               /* 图形栈没起来：没有 fb 设备 */
    if (phys) *phys = gfx_fb_phys();
    if (w) *w = pw;
    if (h) *h = ph;
    if (pitch) *pitch = pp;
    if (size) *size = pp * ph;
    return 0;
}

/* v1.76：fd 是不是控制台（ioctl 分流用：termios/VT 走这条线） */
int vfs_console_fd(int fd) {
    struct file *f = fd_get(fd);
    return f && f->type == F_CONSOLE;
}

/* ============================================================
 * v1.75 — memfd_create + inotify（山③火狐地基）
 * 火狐的 WebRender 共享内存走 memfd+shm 路径，GLib 的文件监控
 * 走 inotify——这两族调用以前压根没有，程序进门就撞墙。
 * ============================================================ */

/* memfd_create(name, flags)：领一条匿名内存文件记录。
 * name/flags 都装没事（真内核也只拿 name 做 /proc/<fd>/fd 名），
 * 大小先记 0，ftruncate 才从池里划地盘。 */
long vfs_memfd_create(void) {
    struct proc *p = (struct proc *)proc_cur();
    if (!p) return -9;
    int fd = -1;
    for (int i = 0; i < NOFILE; i++)
        if (!p->fds[i]) { fd = i; break; }
    if (fd < 0) return -24;                  /* -EMFILE */
    struct file *f = 0;
    for (int i = 0; i < NFILE; i++)
        if (!fpool[i].used) { f = &fpool[i]; break; }
    if (!f) return -24;
    f->used = 1; f->refcnt = 1; f->type = F_MEMFD;
    f->pos = 0; f->size = 0; f->memfd_base = 0;
    p->fds[fd] = f;
    return (long)fd;
}

/* ftruncate(fd, len)：memfd 定长——第一次调用从池里划一块
 * 页对齐的物理区并清零；再调只认缩（扩容要搬家，不做）。 */
long vfs_memfd_ftruncate(int fd, u64 len) {
    struct file *f = fd_get(fd);
    if (!f) return -9;
    if (f->type != F_MEMFD) return -22;      /* -EINVAL：只对 memfd 有意义 */
    if (len == 0 || len > MEMFD_MAXSZ) return -22;
    len = (len + 0xFFFUL) & ~0xFFFUL;        /* 页对齐 */
    if (!f->memfd_base) {
        if (memfd_pool_cur + len > MEMFD_POOL_END) return -12;  /* -ENOMEM */
        f->memfd_base = memfd_pool_cur;
        memfd_pool_cur += len;
        for (u64 k = 0; k < len; k++) ((u8 *)f->memfd_base)[k] = 0;
    }
    if (len < f->size) f->size = (u32)len;   /* 只许缩 */
    f->pos = 0;
    return 0;
}

/* mmap 用：memfd 的池物理基址（0 = 不是 memfd 或还没定长） */
u64 vfs_memfd_phys(int fd) {
    struct file *f = fd_get(fd);
    if (!f || f->type != F_MEMFD) return 0;
    return f->memfd_base;
}

/* v1.75：这个 fd 是不是 memfd（ftruncate 分流用） */
int vfs_is_memfd(int fd) {
    struct file *f = fd_get(fd);
    return f && f->type == F_MEMFD;
}

/* inotify_init1(flags)：领一个监听 fd。ino 字段挪用当 watch
 * 描述符计数器（F_INOTI 用不到 inode）。 */
long vfs_inotify_init(void) {
    struct proc *p = (struct proc *)proc_cur();
    if (!p) return -9;
    int fd = -1;
    for (int i = 0; i < NOFILE; i++)
        if (!p->fds[i]) { fd = i; break; }
    if (fd < 0) return -24;
    struct file *f = 0;
    for (int i = 0; i < NFILE; i++)
        if (!fpool[i].used) { f = &fpool[i]; break; }
    if (!f) return -24;
    f->used = 1; f->refcnt = 1; f->type = F_INOTI;
    f->pos = 0; f->size = 0; f->ino = 0; f->memfd_base = 0;
    p->fds[fd] = f;
    return (long)fd;
}

/* inotify_add_watch(fd, path, mask)：路径存在就发 watch 描述符。
 * mask 装没事——事件我们不产（MFS 没有改动通知的钩子），
 * GLib 拿到合法 fd+wd 就能把 GFileMonitor 架起来。 */
long vfs_inotify_add_watch(int fd, const char *path) {
    struct file *f = fd_get(fd);
    if (!f || f->type != F_INOTI) return -9;
    if (vfs_access(path, 0) != 0) return -2; /* -ENOENT */
    return (long)++f->ino;                   /* wd 从 1 递增 */
}

/* inotify_rm_watch(fd, wd)：账面除名，永远成功 */
long vfs_inotify_rm_watch(int fd, int wd) {
    struct file *f = fd_get(fd);
    if (!f || f->type != F_INOTI) return -9;
    (void)wd;
    return 0;
}

/* ---- v1.70：chdir——切进程工作目录 ----
 * 相对路径解析的另一半：先拼绝对路径，确认它是个目录（MFS 或
 * procfs 都行）才落账。getcwd 报的就是这份账。 */
long vfs_chdir(const char *path) {
    char pbuf[160];
    path = path_abs(path, pbuf, sizeof(pbuf));
    if (path_is_proc(path)) {
        int node = procfs_node(path);
        if (node < 0) return -2;
        if (!procfs_is_dir(node)) return -20;
        proc_cwd_set((struct proc *)proc_cur(), path);
        return 0;
    }
    int ino = mfs_vfs_lookup(path);
    if (ino < 0) return -2;                   /* -ENOENT */
    int type = 0; u32 sz;
    if (mfs_vstat(ino, &type, &sz) || type != MFS_T_DIR) return -20;   /* -ENOTDIR */
    proc_cwd_set((struct proc *)proc_cur(), path);
    return 0;
}

/* ---- v1.70：定偏移写（pwrite64 底座）----
 * 与 vfs_write 的区别：不动 fd 的读写指针。busybox 的 cp 往
 * 新文件灌内容走它。只对 MFS 文件开放（裸盘/procfs/管道不接）。 */
long vfs_pwrite(int fd, const void *buf, u32 n, u64 off) {
    struct file *f = fd_get(fd);
    if (!f) return -9;
    if (f->type != F_MFS) return -29;        /* -ESPIPE：这类 fd 不支持 */
    return mfs_vwrite((int)f->ino, (u32)off, buf, n);
}

/* ---- v1.70：access(2)——文件在不在/能不能碰 ----
 * 以前恒回 -2（全说没有），busybox 一开场就撞墙。现在：procfs
 * 节点、裸盘登记表、MFS 里查得到就算存在（F_OK）；其他模式位
 * 一律放行（教学内核单用户，权限全开）。 */
long vfs_access(const char *path, int mode) {
    (void)mode;
    char pbuf[160];
    path = path_abs(path, pbuf, sizeof(pbuf));
    if (path_is_proc(path)) return procfs_node(path) >= 0 ? 0 : -2;
    if (rawfile_lookup(path) >= 0) return 0;
    return mfs_vfs_lookup(path) >= 0 ? 0 : -2;
}
