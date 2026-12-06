/* ============================================================
 * MiniOS v1.12/1.13 — Linux 兼容层（翻译官）
 * 目标：让「真正的 Linux 程序」（静态 ELF，用 syscall 指令）
 *   直接在 MiniOS 上跑。原理与 WSL 同源：程序以为自己在跟
 *   Linux 内核说话，中间这个翻译官把 Linux 的调用号和参数
 *   翻成 MiniOS 自己的服务。
 * v1.12 第一级：write/exit/read，跑通纯汇编 hello。
 * v1.13 第二级：brk + arch_prctl(TLS) + auxv 栈布置，
 *   跑通 gcc 编译的 glibc 静态 C 程序。
 *
 * syscall 指令与 int 0x80 的区别：
 *   - 进内核不换栈、不压 SS/RSP（用户 rsp 要自己保存）；
 *   - 返回地址存 RCX，rflags 存 R11，sysretq 原路送回；
 *   - 需要 MSR：EFER.SCE 开指令、STAR 放段选择子、
 *     LSTAR 放入口地址、FMASK 掩 rflags。
 * ============================================================ */
#include "kernel.h"

/* ---- Linux x86-64 调用号 ---- */
#define LNX_READ          0
#define LNX_WRITE         1
#define LNX_MMAP          9
#define LNX_MPROTECT      10
#define LNX_MUNMAP        11
#define LNX_BRK           12
#define LNX_RT_SIGACTION  13
#define LNX_RT_SIGPROCMASK 14
#define LNX_IOCTL         16
#define LNX_WRITEV        20
#define LNX_ACCESS        21
#define LNX_GETTIMEOFDAY  31
#define LNX_GETPID        39
#define LNX_GETUID        102
#define LNX_GETGID        103
#define LNX_GETEUID       104
#define LNX_GETEGID       105
#define LNX_UNAME         122
#define LNX_CLOCK_GETTIME 228
#define LNX_FUTEX         202
#define LNX_EXIT          60
#define LNX_ARCH_PRCTL    158
#define LNX_EXIT_GROUP    231
#define LNX_SET_TID_ADDR  218
#define LNX_SET_ROBUST_LIST 273
#define LNX_PRLIMIT64     302
#define LNX_GETRANDOM     318
#define LNX_RSEQ          334
/* ---- v1.18：进程家族 ---- */
#define LNX_CLONE         56
#define LNX_FORK          57
#define LNX_EXECVE        59
#define LNX_WAIT4         61
#define LNX_KILL          62
#define LNX_GETPPID       110
/* ---- v1.19：文件描述符 ---- */
#define LNX_OPEN          2
#define LNX_CLOSE         3
#define LNX_FSTAT         5
#define LNX_LSEEK         8
#define LNX_PREAD         17     /* v1.20：定偏移读（ld.so 映射动态库用） */
#define LNX_MADVISE       28     /* v1.20：内存使用建议，装没事 */
#define LNX_OPENAT        257    /* glibc 的 fopen 走 openat */
#define LNX_NEWFSTATAT    262    /* glibc 的 stat 走 newfstatat */
/* ---- v1.21：网络（socket 系统调用）---- */
#define LNX_SOCKET        41     /* socket(domain, type, protocol) */
#define LNX_CONNECT       42     /* connect(fd, sockaddr*, len) */
#define LNX_SENDTO        44     /* glibc 的 send() 底下走 sendto */
#define LNX_RECVFROM      45     /* glibc 的 recv() 底下走 recvfrom */
/* ---- v1.22：管道、睡眠与小零件 ---- */
#define LNX_PIPE          22     /* pipe(fildes[2]) */
#define LNX_PIPE2         293    /* glibc 的 pipe() 底下走 pipe2(fds, 0) */
#define LNX_DUP           32     /* dup(oldfd)：找最小空格 */
#define LNX_DUP2          33     /* dup2(oldfd, newfd) */
#define LNX_NANOSLEEP     35     /* nanosleep(req, rem)：睡一会儿 */
#define LNX_FCNTL         72     /* fcntl：glibc 偶尔问一句，装没事 */
#define LNX_GETCWD        79     /* getcwd(buf, size)：MiniOS 只有 / */
#define LNX_CLOCK_NANOSLEEP 230  /* clock_nanosleep(clk, flags, req, rem) */
/* ---- v1.25：目录遍历与文件操作 ---- */
#define LNX_RENAME        82     /* rename(old, new) */
#define LNX_MKDIR         83     /* mkdir(path, mode)：mode 装没事 */
#define LNX_RMDIR         84     /* rmdir(path) */
#define LNX_UNLINK        87     /* unlink(path)：删文件 */
#define LNX_GETDENTS64    217    /* getdents64(fd, dirp, count)：目录项批量读 */
#define AT_FDCWD          (-100) /* openat 的「相对当前目录」记号 */

/* arch_prctl 的功能码（x86_64，注意是 0x1001 起，不是十进制 1001——
   第一版写成十进制，ARCH_SET_FS 永远匹配不上，glibc 直接报 TLS 错） */
#define ARCH_SET_GS   0x1001
#define ARCH_SET_FS   0x1002
#define ARCH_GET_FS   0x1003
#define ARCH_GET_GS   0x1004
#define MSR_FS_BASE   0xC0000100
#define MSR_GS_BASE   0xC0000101

/* linux_syscall 的返回值约定：exit 用特殊值通知汇编走「回 ring 0」路径
   （SYSC_EXIT_MAGIC 定义在 kernel.h，v1.18 起 proc.c 也要用） */

/* ---- MSR 读写（内核首次使用 syscall 指令，必须先配置） ---- */
static inline void wrmsr(u32 msr, u64 val) {
    u32 lo = (u32)val, hi = (u32)(val >> 32);
    asm volatile("wrmsr" : : "c"(msr), "a"(lo), "d"(hi));
}
static inline u64 rdmsr(u32 msr) {
    u32 lo, hi;
    asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((u64)hi << 32) | lo;
}

#define MSR_EFER   0xC0000080
#define MSR_STAR   0xC0000081
#define MSR_LSTAR  0xC0000082
#define MSR_FMASK  0xC0000084
#define EFER_SCE   0x01

extern void syscall_stub(void);   /* user.asm：syscall 指令的内核入口 */

/* syscall 进内核不换栈：这里备一个专用内核栈（单用户任务模型下安全） */
static u64 sysc_stack[4096] __attribute__((aligned(16)));
u64 sysc_krsp;   /* user.asm 读：内核栈顶 */
u64 sysc_ursp;   /* user.asm 读写：用户 rsp 暂存 */

void linuxabi_init(void) {
    /* EFER 打开 SCE 位：允许执行 syscall 指令（stage2 只开了 LME） */
    u64 efer = rdmsr(MSR_EFER);
    wrmsr(MSR_EFER, efer | EFER_SCE);

    /* STAR：bits 47:32 = 内核 CS（16 位），SS 由硬件强制 = CS+8；
       bits 63:48 = sysret 用户段基：SS = 该值+8、CS = 该值+16
       （都强制 RPL3——用户数据必须在用户代码下面紧挨着，
       这是 AMD/Intel 的真实约定，Linux 的 GDT 就是这么排的）。
       内核段对：CS=0x50、SS=0x58（gdt.c 相邻对）；
       用户段基写 0x20 → sysret 给出 CS=0x33、SS=0x2B，与真 Linux
       用户态完全一致，enter_user 也用同一对。
       坑（v1.14 实测）：这里曾写 0x2028，以为 63:56=CS、55:48=SS，
       结果 sysret 装进用户态的是 0x203B/0x2033 两个野选择子
       （超出 GDT limit）。QEMU 对 sysret 装段不校验（描述符缓存
       直接写死平坦段），程序照跑，直到下一次时钟中断 iretq 重装
       CS 才 #GP——错误码 0x2038，即「开机 10 秒内跑 linux2 必崩」
       的真相（其实跟开机多久无关，崩在程序第一次 syscall 之后的
       第一个时钟 tick；程序快过 tick 就逃逸，所以时崩时不崩）。 */
    wrmsr(MSR_STAR, ((u64)0x20 << 48) | ((u64)0x50 << 32));

    /* LSTAR：syscall 跳进内核的落点 */
    wrmsr(MSR_LSTAR, (u64)syscall_stub);

    /* FMASK：进内核期间清 IF（关中断），r11 里存的是用户完整 rflags，
       sysret 原样恢复——中断状态不受影响 */
    wrmsr(MSR_FMASK, ~0x200ULL);

    sysc_krsp = (u64)&sysc_stack[4096];
    /* v1.18：进程档案还没建时（裸 linux 程序），桩用全局默认值 */
    cur_ursp_slot = &sysc_ursp;
    cur_kstack_top = sysc_krsp;
}

/* ---- v1.13：程序堆（brk）----
 * 真 Linux 里内核给每个进程记一个 program break（堆顶），
 * 初始在 bss 结尾，glibc 用 sbrk/brk 往上要内存（TLS、stdio 缓冲）。
 * v1.18 起每进程一份（存进程档案），fork 的子进程继承，
 * exec 后重设——父子进程的堆互不干扰。 */
void linuxabi_set_brk(u64 start) {
    struct proc *p = (struct proc *)proc_cur();
    if (!p) return;
    p->brk_min = p->brk_cur = (start + 0xFFF) & ~0xFFFULL;
    p->brk_max = 0x5F0000;       /* 离用户栈顶（0x5FF000）留一页保险 */
}

/* ---- v1.17：mmap 区（匿名映射）----
 * glibc 的 malloc 对大块内存（默认 >128KB）不走 brk 走 mmap。
 * 静态程序：链接在 0x400000 起，用户区下半段 0x200000~0x400000
 * 平时空着——正好当 mmap 区，从下往上 bump 分配。
 * 动态程序（v1.20）：mmap 区挪到高位 0x840000~0xBFF000——ld.so
 * 装在 0x800000，约 2.1MB 的 libc 由 ld.so mmap 进来，下半段装不下。 */
#define MMAP_BASE  0x200000UL
#define MMAP_TOP   0x3F0000UL       /* 离程序区（0x400000）留 64KB 保险 */
#define MMAP_DYN_BASE 0x840000UL    /* v1.20：动态程序的 mmap 区（ld.so 上面） */
#define MMAP_DYN_TOP  0xBFF000UL

void linuxabi_reset_mmap(void) {
    struct proc *p = (struct proc *)proc_cur();
    if (!p) return;
    if (linux_interp_base) {                 /* 动态程序：挪到高位区 */
        p->mmap_base = MMAP_DYN_BASE;
        p->mmap_top = MMAP_DYN_TOP;
    } else {
        p->mmap_base = MMAP_BASE;
        p->mmap_top = MMAP_TOP;
    }
    p->mmap_cur = p->mmap_base;
}

static u64 do_mmap(u64 addr, u64 len) {
    struct proc *p = (struct proc *)proc_cur();
    u64 base = p ? p->mmap_base : MMAP_BASE;
    u64 top  = p ? p->mmap_top  : MMAP_TOP;
    u64 cur = p ? p->mmap_cur : base;
    if (len == 0) return (u64)-22;              /* -EINVAL */
    len = (len + 0xFFF) & ~0xFFFULL;            /* 按页对齐 */
    if (addr) {                                  /* 带地址：MAP_FIXED 语义 */
        if (addr < base || addr + len > top) return (u64)-12; /* -ENOMEM */
        for (u64 k = 0; k < len; k++) ((u8 *)addr)[k] = 0;
        return addr;
    }
    if (cur + len > top) return (u64)-12;
    u64 ret = cur;
    if (p) p->mmap_cur = cur + len;
    for (u64 k = 0; k < len; k++) ((u8 *)ret)[k] = 0;
    return ret;
}

/* ---- v1.13：布置 glibc 期待的用户栈 ----
 * Linux 程序 _start 一进来就从 rsp 里读 argc/argv/envp/auxv
 * （auxv 是内核塞给程序的「启动参数小纸条」，glibc 没它起不来：
 * AT_PAGESZ 页大小、AT_RANDOM 栈金丝雀种子、AT_PHDR 自己的头……）。
 * 真 Linux 由内核搭好这页栈，这里照着搭一份。
 * v1.18：去掉 static——execve 换程序时也要重新搭。
 * v1.20：动态程序跳进的是 ld.so 的入口，但 AT_ENTRY 仍要写
 * 主程序入口（ld.so 链接完跳过去的地方）；AT_BASE 告诉 ld.so
 * 自己被装在了哪。两个值由 linux6 命令提前放进全局变量。 */
u64 linux_interp_base = 0;    /* 动态：ld.so 装载基址；静态：0 */
u64 linux_prog_entry = 0;     /* 动态：主程序入口（AT_ENTRY 用） */

/* ---- v1.25：真实 argv（busybox ls / 这类「程序名 + 参数」用）。
 * shell 填好 linux_argv/linux_argc 再调 linux_exec；用完清 0。
 * 不填就维持老行为：单参数 "minios-prog"。 */
const char *linux_argv[8];
int linux_argc = 0;

u64 linux_stack_init(u64 entry, u64 phdr, u32 phnum) {
    u64 top = LINUX_STACK_TOP;

    /* argv 字符串和 AT_RANDOM 的 16 字节种子放栈顶附近。
       v1.25：有真实 argv 就逐个拷到栈顶区（从顶往下排），
       没有则维持单参数 "minios-prog"。 */
    const char *prog = "minios-prog";
    if (linux_argc > 0) prog = 0;
    char *sp = (char *)(top - 16);
    u64 argv_ptrs[8];
    int argc;
    if (prog) {
        for (int i = 0; prog[i]; i++) sp[i] = prog[i];
        sp[11] = 0;
        argv_ptrs[0] = (u64)sp;
        argc = 1;
    } else {
        /* 从 top-48 往下放：top-32 那块留给 AT_RANDOM 种子（下面写） */
        char *cur = (char *)(top - 48);
        for (int i = 0; i < linux_argc; i++) {
            const char *src = linux_argv[i];
            int n = 0;
            while (src[n]) n++;
            cur -= (u64)(n + 1);
            for (int j = 0; j <= n; j++) cur[j] = src[j];
            argv_ptrs[i] = (u64)cur;
        }
        argc = linux_argc;
    }

    u8 *rnd = (u8 *)(top - 32);
    for (int i = 0; i < 16; i++) rnd[i] = (u8)(0x9E + i * 7);
    u64 rndp = (u64)rnd;

    /* auxv 键值对（key, value），AT_NULL 结尾 */
    u64 aux[][2] = {
        {3, phdr},        /* AT_PHDR   程序头在哪 */
        {4, 56},          /* AT_PHENT  每项大小 */
        {5, phnum},       /* AT_PHNUM  几项 */
        {6, 4096},        /* AT_PAGESZ */
        {7, linux_interp_base},   /* AT_BASE  ld.so 装在哪（静态为 0，glibc 不看） */
        {9, linux_prog_entry ? linux_prog_entry : entry},  /* AT_ENTRY 程序入口 */
        {11, 1000}, {12, 1000}, {13, 1000}, {14, 1000},   /* uid/euid/gid/egid */
        {17, 100},        /* AT_CLKTCK 时钟滴答（sysconf 用） */
        {23, 0},          /* AT_SECURE 非安全模式 */
        {25, rndp},       /* AT_RANDOM 金丝雀种子 */
        {31, argv_ptrs[0]},  /* AT_EXECFN 程序名 */
        {0, 0},           /* AT_NULL   结束 */
    };
    int naux = sizeof(aux) / sizeof(aux[0]);

    /* argc + argv[argc+1] + envp[1] + auxv（v1.25：argc 可变） */
    u64 need = 8 + (u64)(argc + 1) * 8 + 8 + (u64)naux * 16;
    u64 rsp = (top - need) & ~0xFULL;
    u64 *p = (u64 *)rsp;
    *p++ = (u64)argc;         /* argc */
    for (int i = 0; i < argc; i++) *p++ = argv_ptrs[i];
    *p++ = 0;                 /* argv 结尾 */
    *p++ = 0;                 /* envp 结尾（空环境，v1.26 再布真环境） */
    for (int i = 0; i < naux; i++) { *p++ = aux[i][0]; *p++ = aux[i][1]; }
    return rsp;
}

/* ---- v1.13：glibc 程序一键启动（装载后调用） ----
 * v1.18：先登记主进程（42 号），brk/mmap 归到它名下。 */
void linux_exec(u64 entry, u64 brk_start, u64 phdr, u32 phnum) {
    proc_create_main();
    linuxabi_set_brk(brk_start);
    linuxabi_reset_mmap();
    u64 sp = linux_stack_init(entry, phdr, phnum);
    enter_user(entry, sp);
}

/* ---- 翻译官本体：Linux 调用 → MiniOS 服务 ----
 * 参数就是用户寄存器原样：nr=rax, a1=rdi, a2=rsi, a3=rdx, a4=r10。
 * frame = 内核栈上的 15 寄存器现场（v1.18：fork 抄它、exec 改写它）。*/
u64 dbg_last_sysc = 0xFFFFFFFF;   /* v1.14 调试：最近一次 syscall 调用号 */

/* ---- v1.21：socket fd 小表 ----
 * 网络连接不走 vfs 的 fd 表（那是 MFS 文件的），单独开 4 个槽，
 * fd 从 100 起，跟文件 fd（0~15）永远不撞。单连接 TCP 内核
 * 只有一路，槽只是记账：哪个 fd 已经 connect 过。 */
static int sock_open[4];             /* 0=空 1=占用 */
static int sock_slot(int fd) {
    int i = fd - 100;
    return (i >= 0 && i < 4 && sock_open[i]) ? i : -1;
}

static u64 syscall_dispatch(u64 nr, u64 a1, u64 a2, u64 a3, u64 a4, u64 *frame) {
    switch (nr) {
    case LNX_WRITE:
        /* v1.21：fd>=100 是 socket——write 到网络 = tcp_send。
           成功按 Linux 语义返回写入字节数。 */
        if (a1 >= 100) {
            if (sock_slot((int)a1) < 0) return (u64)-9;   /* -EBADF */
            if (tcp_send((const u8 *)a2, (u32)a3) != 0) return (u64)-1;
            return a3;
        }
        /* write(fd, buf, count)：v1.19 起统一走 vfs——fd 表里
           0/1/2 是控制台（画屏），其余是 MFS 磁盘文件。
           没进程档案的裸程序（linux 命令）保留老路。 */
        if (!proc_cur()) {
            if (a1 == 1 || a1 == 2) {
                sched_hold(1);
                const char *p = (const char *)a2;
                for (u64 i = 0; i < a3; i++)
                    console_putc(p[i]);
                sched_hold(0);
                return a3;                   /* Linux 语义：返回写入字节数 */
            }
            return (u64)-9;                  /* -EBADF：fd 不认识 */
        }
        return (u64)vfs_write((int)a1, (const void *)a2, (u32)a3);
    case LNX_EXIT:
    case LNX_EXIT_GROUP:
        /* exit(code)：主进程走「回 shell」老路；子进程变僵尸等
           wait 来收（v1.18），调度器下个 tick 收尸。
           v1.19：退场前把 fd 表还掉（MFS 文件记录引用数 -1）。 */
        if (proc_cur_is_main()) {
            vfs_proc_exit((struct proc *)proc_cur());
            user_exit_code = (int)a1;
            return SYSC_EXIT_MAGIC;
        }
        proc_child_exit((int)a1);        /* noreturn */
        return 0;
    case LNX_READ:
        /* v1.21：fd>=100 是 socket——read 从网络收 = tcp_recv。
           >0 收到字节数；0 = 对方关连接（EOF）；-1 超时翻成
           -EAGAIN(-11)，glibc 的阻塞 read 会自己重试。 */
        if (a1 >= 100) {
            if (sock_slot((int)a1) < 0) return (u64)-9;
            int r = tcp_recv((u8 *)a2, (u32)a3, 500);
            if (r > 0) return (u64)r;
            if (r == 0) return 0;
            return (u64)-11;
        }
        /* v1.17：read(0) 从键盘读一行（回车结束），带回显和退格。
           syscall 进内核时 IF=0（FMASK 清的），键盘中断进不来——
           先 sti 开中断再轮询队列，返回前 cli 恢复。
           ↑/↓ 在队列里是 1/2，不是可打印字符，丢弃。 */
        if (a1 == 0) {
            u64 n = 0;
            char *buf = (char *)a2;
            if (a3 == 0) return 0;
            for (;;) {
                int c;
                asm volatile("sti");
                while ((c = kbd_getchar()) < 0) { }
                asm volatile("cli");
                if (c == 1 || c == 2) continue;          /* 方向键，忽略 */
                if (c == '\n') {
                    buf[n++] = '\n';
                    sched_hold(1); console_putc('\n'); sched_hold(0);
                    break;
                }
                if (c == '\b' || c == 127) {             /* 退格 */
                    if (n) {
                        n--;
                        sched_hold(1);
                        console_putc('\b'); console_putc(' '); console_putc('\b');
                        sched_hold(0);
                    }
                    continue;
                }
                if (c >= 32 && c < 127 && n < a3) {      /* 可打印字符 */
                    buf[n++] = (char)c;
                    sched_hold(1); console_putc((char)c); sched_hold(0);
                }
                if (n >= a3) break;                      /* 缓冲满了也返回 */
            }
            return n;
        }
        /* v1.19：fd 0 之外的读走 vfs（MFS 文件）；裸程序维持 EOF */
        if (proc_cur())
            return (u64)vfs_read((int)a1, (void *)a2, (u32)a3);
        return 0;                            /* 其他 fd：EOF（从简） */
    case LNX_BRK:
        /* brk(addr)：addr=0 查询；合法地址就抬堆顶，返回新堆顶；
           越界失败返回当前堆顶（glibc 靠对比返回值判断成败）。
           v1.18：堆指针每进程一份。 */
        {
            struct proc *p = (struct proc *)proc_cur();
            if (!p) return (u64)-12;
            if (a1 == 0) return p->brk_cur;
            if (a1 < p->brk_min || a1 >= p->brk_max) return p->brk_cur;
            p->brk_cur = a1;
            return p->brk_cur;
        }
    case LNX_ARCH_PRCTL:
        /* arch_prctl(code, addr)：glibc 启动时 ARCH_SET_FS 设 TLS 基址。
           FS/GS 的 base 走 MSR（内核不使用这两个段，随便给程序用）。
           v1.18：设完同步进进程档案，切进程才不会丢。 */
        switch (a1) {
        case ARCH_SET_FS: wrmsr(MSR_FS_BASE, a2); proc_arch_set_fs(a2); return 0;
        case ARCH_SET_GS: wrmsr(MSR_GS_BASE, a2); return 0;
        case ARCH_GET_FS: if (a2) *(u64 *)a2 = rdmsr(MSR_FS_BASE); return 0;
        case ARCH_GET_GS: if (a2) *(u64 *)a2 = rdmsr(MSR_GS_BASE); return 0;
        default: return (u64)-22;            /* -EINVAL */
        }
    case LNX_SET_TID_ADDR:
        /* v1.18：tid = 自己的 pid（原来是恒定 42） */
        {
            struct proc *p = (struct proc *)proc_cur();
            return p ? (u64)p->pid : 42;
        }
    case LNX_SET_ROBUST_LIST:
        return 0;                            /* 线程登记，单程序用不上，装没事 */
    case LNX_MPROTECT:
        return 0;                            /* 改页保护：整段页表权限一样，装没事 */
    case LNX_PRLIMIT64:
        /* prlimit64(pid, res, new, old)：只支持查询（new=0），
           报个 8MB 栈上限糊弄过去。 */
        if (a4) { *(u64 *)a4 = 8 * 1024 * 1024; *((u64 *)a4 + 1) = ~0ULL; }
        return 0;
    case LNX_MMAP:
        /* v1.17：真 mmap（匿名映射）。glibc 的 malloc 对大块内存
           （默认 >128KB）走 mmap——以前返回 -ENOSYS，大块直接失败。
           MAP_PRIVATE|MAP_ANONYMOUS 从 mmap 区 bump 分配并清零。
           v1.20：文件映射（fd 有效且非匿名）——ld.so 加载动态库
           全靠它：先 mmap 整个文件读头，再按段 MAP_FIXED 盖上去。
           做法从简：分配清零后把文件内容从偏移处读进映射区，
           效果等同（我们没有页保护，写映射就是写内存）。 */
        if (a4 & 0x20)                       /* MAP_ANONYMOUS */
            return do_mmap(a1, a2);
        {
            u64 fd = frame[7];               /* 第 5 参：用户 r8（fd） */
            u64 off = frame[6];              /* 第 6 参：用户 r9（文件偏移） */
            u64 ret = do_mmap(a1, a2);       /* 分配（清零） */
            if ((long)ret < 0) return ret;
            if (vfs_pread((int)fd, (void *)ret, (u32)a2, off) < 0)
                return (u64)-9;              /* -EBADF：读不出来 */
            return ret;
        }
    case LNX_MUNMAP:
        return 0;                            /* bump 分配不回收，装没事 */
    case LNX_PREAD:
        /* pread64(fd, buf, count, offset)：定偏移读，不挪 fd 指针。
           ld.so 打开 libc.so.6 后靠它按偏移取 ELF 头和段内容。 */
        return (u64)vfs_pread((int)a1, (void *)a2, (u32)a3, a4);
    case LNX_MADVISE:
        return 0;                            /* 内存使用建议：整段页表权限一样，装没事 */
    case LNX_RT_SIGACTION:
    case LNX_RT_SIGPROCMASK:
    case LNX_FUTEX:
        return 0;                            /* 信号/锁：单程序模型装没事 */
    case LNX_IOCTL:
        return (u64)-25;                     /* -ENOTTY：不是终端设备 */
    case LNX_ACCESS:
        return (u64)-2;                      /* -ENOENT：文件系统还没接进来 */
    case LNX_GETPID:
        /* v1.18：真 pid（原来是恒定 42） */
        {
            struct proc *p = (struct proc *)proc_cur();
            return p ? (u64)p->pid : 42;
        }
    case LNX_GETPPID:
        /* v1.18：父进程 pid（主进程没有父，报 0） */
        {
            struct proc *p = (struct proc *)proc_cur();
            return p ? (u64)p->parent_pid : 0;
        }
    case LNX_GETUID:
    case LNX_GETGID:
    case LNX_GETEUID:
    case LNX_GETEGID:
        return 1000;                         /* 与 auxv 里的 uid 一致 */
    case LNX_WRITEV:
        /* writev(fd, iovec[], count)：逐段输出，返回总字节数 */
        if (a1 == 1 || a1 == 2) {
            u64 total = 0;
            for (u64 i = 0; i < a3; i++) {
                const u64 *iov = (const u64 *)a2 + i * 2;
                const char *p = (const char *)iov[0];
                for (u64 k = 0; k < iov[1]; k++) console_putc(p[k]);
                total += iov[1];
            }
            return total;
        }
        return (u64)-9;
    case LNX_UNAME: {
        /* uname(buf)：glibc 的 utsname 是 6 个 65 字节字段 */
        struct { char f[65]; } *u = (void *)a2;
        static const char *fields[] = {
            "Linux", "minios", "5.10.0-minios", "#1 MiniOS compat", "x86_64", "(none)"
        };
        for (int i = 0; i < 6; i++) {
            int j = 0;
            for (; fields[i][j]; j++) u[i].f[j] = fields[i][j];
            u[i].f[j] = 0;
        }
        return 0;
    }
    case LNX_GETTIMEOFDAY:
    case LNX_CLOCK_GETTIME: {
        /* 系统时间：sys_ticks 100Hz，只有「开机以来」的相对时间。
           gettimeofday 给 {sec, usec}，clock_gettime 给 {sec, nsec}。 */
        u32 t = sys_ticks;
        u64 sec = t / 100, sub = t % 100;
        if (nr == LNX_GETTIMEOFDAY) {
            u64 *tv = (void *)a1;            /* gettimeofday(tv, tz) */
            tv[0] = sec; tv[1] = sub * 10000;
        } else {
            u64 *ts = (void *)a2;            /* clock_gettime(clk, ts)：ts 在第二个参数！ */
            ts[0] = sec; ts[1] = sub * 10000000UL;
        }
        return 0;
    }
    case LNX_GETRANDOM: {
        /* getrandom(buf, len)：没有熵源，用固定种子的 xorshift 凑合
           （栈金丝雀之类不靠它保命） */
        u8 *p = (u8 *)a1;
        u32 s = 0x1234ABCDu ^ sys_ticks;
        for (u64 k = 0; k < a2; k++) {
            s ^= s << 13; s ^= s >> 17; s ^= s << 5;
            p[k] = (u8)s;
        }
        return a2;
    }
    case LNX_RSEQ:
        return (u64)-38;                     /* -ENOSYS：glibc 会自己降级 */
    /* ---- v1.18：进程家族 ----
     * glibc 的 fork() 在 x86-64 上走 clone(56)，flags 只带
     * SIGCHLD + 子进程 tid 登记（无 CLONE_VM），照 fork 语义办。 */
    case LNX_FORK:
    case LNX_CLONE:
        return (u64)proc_do_fork(frame);
    case LNX_WAIT4:
        /* wait4(pid, status, options, rusage)：阻塞等子进程 */
        return (u64)proc_do_wait(a1, a2);
    case LNX_KILL:
        return (u64)proc_do_kill(a1, a2);
    case LNX_EXECVE:
        return (u64)proc_do_exec(a1, frame);
    /* ---- v1.19：文件描述符（open/read/write/lseek/fstat）----
     * glibc 的 fopen/fclose/fgets/fprintf 底下就是这几个调用。 */
    case LNX_OPEN:
        return (u64)vfs_open((const char *)a1, (int)a2);
    case LNX_OPENAT:
        /* openat(dirfd, path, flags, mode)：dirfd 只有 AT_FDCWD
           （或绝对路径）有意义，其余当 AT_FDCWD 办。 */
        return (u64)vfs_open((const char *)a2, (int)a3);
    case LNX_CLOSE:
        /* v1.21：fd>=100 是 socket——close = 发 FIN 挂电话 + 清槽 */
        if (a1 >= 100) {
            int s = sock_slot((int)a1);
            if (s < 0) return (u64)-9;
            sock_open[s] = 0;
            tcp_close();
            return 0;
        }
        return (u64)vfs_close((int)a1);
    case LNX_LSEEK:
        return (u64)vfs_lseek((int)a1, (long)a2, (int)a3);
    case LNX_FSTAT:
        return (u64)vfs_fstat((int)a1, (void *)a2);
    case LNX_NEWFSTATAT:
        /* fstatat(dirfd, path, buf, flags)：glibc 的 stat() 走这里 */
        return (u64)vfs_fstatat((int)a1, (const char *)a2, (void *)a3);
    /* ---- v1.21：网络四件套 ----
     * socket → connect → send/recv → close，glibc 程序上网的
     * 完整链路。内核 TCP 栈是单连接的，socket 表只管记账。 */
    case LNX_SOCKET:
        /* socket(domain, type, protocol)：只认 AF_INET(2) +
           SOCK_STREAM(1)，别的先不支持。 */
        if (a1 != 2 || a2 != 1) return (u64)-97;    /* -EAFNOSUPPORT */
        for (int i = 0; i < 4; i++)
            if (!sock_open[i]) { sock_open[i] = 1; return 100 + i; }
        return (u64)-24;                            /* -EMFILE：槽满了 */
    case LNX_CONNECT: {
        /* connect(fd, sockaddr_in*, len)：地址结构里 sin_port 在
           偏移 2（大端两字节），sin_addr 在偏移 4（网络序）——
           tcp_connect 要的正是这种大端存法，照抄不解码。 */
        if (sock_slot((int)a1) < 0) return (u64)-9;
        const u8 *sa = (const u8 *)a2;
        u16 port = (u16)((sa[2] << 8) | sa[3]);
        u32 ip = ((u32)sa[4] << 24) | ((u32)sa[5] << 16) |
                 ((u32)sa[6] << 8)  | (u32)sa[7];
        return (u64)tcp_connect(ip, port);
    }
    case LNX_SENDTO:
        /* sendto(fd, buf, len, flags, addr, addrlen)：glibc 的
           send() 底下走它，已连接的 TCP 不看后两个参数。 */
        if (sock_slot((int)a1) < 0) return (u64)-9;
        if (tcp_send((const u8 *)a2, (u32)a3) != 0) return (u64)-1;
        return a3;
    case LNX_RECVFROM:
        /* recvfrom(fd, buf, len, flags, ...)：glibc 的 recv() 底下
           走它。超时翻成 -EAGAIN(-11)。 */
        if (sock_slot((int)a1) < 0) return (u64)-9;
        {
            int r = tcp_recv((u8 *)a2, (u32)a3, 500);
            if (r > 0) return (u64)r;
            if (r == 0) return 0;                   /* 对方关连接 = EOF */
            return (u64)-11;
        }
    /* ---- v1.22：管道、睡眠与小零件 ---- */
    case LNX_PIPE:
    case LNX_PIPE2:
        /* pipe(fildes[2])：fildes[0]=读端 fildes[1]=写端。
           glibc 的 pipe() 底下走 pipe2(fds, 0)，flags=0 时两者一样。 */
        return (u64)vfs_pipe((int *)a1);
    case LNX_DUP:
        /* dup(oldfd)：newfd 传 -1，vfs_dup2 自动找最小空格 */
        return (u64)vfs_dup2((int)a1, -1);
    case LNX_DUP2:
        return (u64)vfs_dup2((int)a1, (int)a2);
    case LNX_NANOSLEEP:
    case LNX_CLOCK_NANOSLEEP: {
        /* nanosleep(req, rem) / clock_nanosleep(clk, flags, req, rem)。
           只支持相对睡（flags=0），时钟 ID 不挑（都当相对）。
           req 是 struct timespec {秒, 纳秒}，100 tick = 1 秒。 */
        u64 flags = (nr == LNX_CLOCK_NANOSLEEP) ? a2 : 0;
        u64 reqp = (nr == LNX_CLOCK_NANOSLEEP) ? a3 : a1;
        u64 remp = (nr == LNX_CLOCK_NANOSLEEP) ? a4 : a2;
        if (flags != 0) return (u64)-22;     /* -EINVAL：绝对睡还没做 */
        if (!reqp) return (u64)-14;          /* -EFAULT */
        u64 sec  = *(u64 *)reqp;
        u64 nsec = *(u64 *)(reqp + 8);
        u64 want = sec * 100 + (nsec + 9999999) / 10000000;   /* 换算成 tick */
        u64 start = sys_ticks;
        while (sys_ticks - start < want) {
            asm volatile("sti");
            asm volatile("hlt");
        }
        if (remp) { *(u64 *)remp = 0; *(u64 *)(remp + 8) = 0; }
        return 0;
    }
    case LNX_GETCWD:
        /* getcwd(buf, size)：MiniOS 只有根目录 /，拷 "/" + NUL 共 2 字节 */
        if (!a1) return (u64)-14;
        if (a2 < 2) return (u64)-34;         /* -ERANGE */
        ((u8 *)a1)[0] = '/';
        ((u8 *)a1)[1] = 0;
        return 2;
    case LNX_FCNTL:
        return 0;                            /* 装没事：glibc 偶尔问一句 */
    /* ---- v1.25：目录遍历与文件操作 ---- */
    case LNX_GETDENTS64:
        /* getdents64(fd, dirp, count)：musl 的 readdir 底下走它 */
        return (u64)vfs_getdents64((int)a1, (void *)a2, (u32)a3);
    case LNX_MKDIR:
        return (u64)vfs_mkdir((const char *)a1);   /* mode 参数装没事 */
    case LNX_RMDIR:
        return (u64)vfs_rmdir((const char *)a1);
    case LNX_UNLINK:
        return (u64)vfs_unlink((const char *)a1);
    case LNX_RENAME:
        return (u64)vfs_rename((const char *)a1, (const char *)a2);
    default:
        return (u64)-38;                     /* -ENOSYS：还没这功能 */
    }
}

/* 对外入口：先翻译，返回前查一遍信号（v1.18 信号边界）。
 * 致命信号在这里了断进程：主进程回 shell（exit 魔数），
 * 子进程变僵尸不返回。 */
u64 linux_syscall(u64 nr, u64 a1, u64 a2, u64 a3, u64 a4, u64 *frame) {
    dbg_last_sysc = nr;
    u64 ret = syscall_dispatch(nr, a1, a2, a3, a4, frame);
    if (proc_deliver_sig())
        return SYSC_EXIT_MAGIC;
    return ret;
}
