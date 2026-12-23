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
#define LNX_RT_SIGRETURN  15     /* v1.30：handler 返回经 restorer 走这里 */
#define LNX_IOCTL         16
#define LNX_WRITEV        20
#define LNX_READV         19     /* v1.40：musl 的 fread 底下走它（x86_64 readv=19，与 writev=20 同排；120 是当初登记错的号） */
#define LNX_ACCESS        21
#define LNX_GETTIMEOFDAY  96     /* v1.73 修正：x86-64 gettimeofday=96
                                  * （31 是 shmctl，v1.40 从别的架构抄错） */
#define LNX_GETPID        39
#define LNX_GETUID        102
#define LNX_GETGID        104    /* v1.54 修正：x86-64 getgid=104（103 是 syslog），
                                    旧号从别的架构抄来，以前恒回 1000 没暴露 */
#define LNX_GETEUID       107    /* v1.54 修正：x86-64 geteuid=107（busybox id 实锤） */
#define LNX_GETEGID       108    /* v1.54 修正：x86-64 getegid=108 */
#define LNX_GETGROUPS     115    /* v1.54：补充组账目（x86-64 getgroups=115，
                                    111 是 getpgrp）——报 0 个，busybox id 安心 */
#define LNX_UNAME         63     /* v1.36 修正：x86-64 的 uname 是 63，
                                    122 其实是 sched_getscheduler——旧号
                                    是从别的架构抄来的笔误，busybox 没调
                                    uname 所以一直没炸，links 踩到了 */
#define LNX_STAT          4      /* v1.36：musl 的 stat() 直接走 4 号，
                                    glibc 才走 newfstatat(262) */
#define LNX_CLOCK_GETTIME 228
#define LNX_FUTEX         202
#define LNX_EXIT          60
#define LNX_GETTID        186     /* v1.67：线程要真 tid，不能再拿 pid 冒充 */
#define LNX_ARCH_PRCTL    158
#define LNX_EXIT_GROUP    231
#define LNX_EPOLL_CREATE1 291     /* v1.67：epoll 三件套（glibc 实测 291） */
#define LNX_EPOLL_WAIT    232
#define LNX_EPOLL_CTL     233
#define LNX_EPOLL_PWAIT   281     /* epoll_pwait：掩码参数忽略，照 wait 办 */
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
#define LNX_TGKILL        234    /* v1.30：glibc 的 raise() 底下走它 */
#define LNX_GETPPID       110    /* x86-64 getppid=110（106 是 setgid，别记混） */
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
/* ---- v1.68：服务端 socket 与多路等待 ---- */
#define LNX_POLL          7      /* poll(fds, nfds, timeout) */
#define LNX_SELECT        23     /* select(nfds, rset, wset, eset, timeval*) */
#define LNX_ACCEPT        43     /* accept(fd, addr, addrlen) */
#define LNX_BIND          49     /* bind(fd, sockaddr*, len) */
#define LNX_LISTEN        50     /* listen(fd, backlog) */
#define LNX_GETSOCKNAME   51     /* getsockname(fd, addr*, addrlen*) */
#define LNX_GETPEERNAME   52     /* getpeername(fd, addr*, addrlen*) */
#define LNX_SETSOCKOPT    54     /* setsockopt(fd, lvl, opt, val, len) */
#define LNX_GETSOCKOPT    55     /* getsockopt(fd, lvl, opt, val, len*) */
#define LNX_TIMERFD_CREATE 283  /* v1.73 修正：x86-64 timerfd_create=283
                                 * （253/254/255 是 inotify 三件套，抄错表） */
#define LNX_TIMERFD_SETTIME 286 /* timerfd_settime（254 是 inotify_add_watch） */
#define LNX_TIMERFD_GETTIME 287 /* timerfd_gettime（255 是 inotify_rm_watch） */
#define LNX_PSELECT6      270    /* pselect6(nfds, r, w, e, timespec*, sigmask*) */
#define LNX_PPOLL         271    /* ppoll(fds, nfds, timespec*, sigmask) */
#define LNX_EVENTFD       284    /* eventfd(initval, flags) */
#define LNX_ACCEPT4       288    /* accept4(fd, addr, addrlen, flags) */
#define LNX_EVENTFD2      290    /* eventfd2(initval, flags) */
/* ---- v1.75：山③火狐地基三件套（号按 asm/unistd_64.h 核对）---- */
#define LNX_INOTIFY_INIT   253   /* inotify_init（老号） */
#define LNX_INOTIFY_ADD_WATCH 254 /* inotify_add_watch(fd, path, mask) */
#define LNX_INOTIFY_RM_WATCH 255 /* inotify_rm_watch(fd, wd) */
#define LNX_GET_ROBUST_LIST 274  /* get_robust_list(pid, head_ptr, len_ptr)；272 是 unshare */
#define LNX_INOTIFY_INIT1  294   /* inotify_init1(flags)；268 是 fchmodat */
#define LNX_MEMFD_CREATE   319   /* memfd_create(name, flags) */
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

/* ---- v1.70：兼容层四档冲刺（小调用 + procfs 配套）----
 * 号段全部按 Linux x86-64 原生号，busybox/glibc 实测对表。 */
#define LNX_LSTAT         6      /* lstat(path, buf)：busybox ls 点文件类型 */
#define LNX_PWRITE64      18     /* pwrite64(fd, buf, n, off)：busybox cp 灌内容 */
#define LNX_MREMAP        25     /* mremap(old, old_sz, new_sz, flags) */
#define LNX_SENDFILE      40     /* sendfile(out, in, off*, n)：cat/cp 快车道 */
#define LNX_CHDIR         80     /* chdir(path)：切工作目录 */
#define LNX_SYMLINK       88     /* symlink(target, linkpath)：MFS 无符号链接 */
#define LNX_READLINK      89     /* readlink(path, buf, sz)：/proc/self/fd/N */
#define LNX_CHMOD         90     /* chmod(path, mode)：存在校验后装没事 */
#define LNX_FCHMOD        91     /* fchmod(fd, mode) */
#define LNX_GETRUSAGE     98     /* getrusage(who, usage)：清零账本 */
#define LNX_SYSINFO       99     /* sysinfo(info)：busybox free/ps 问内存 */
#define LNX_SIGALTSTACK   131    /* sigaltstack(new, old)：装没事 */
#define LNX_EPOLL_CREATE  213    /* epoll_create(size)：size 参数早废弃 */
#define LNX_READLINKAT    267    /* readlinkat(dirfd, path, buf, sz) */
#define LNX_FCHMODAT      268    /* fchmodat(dirfd, path, mode) */
#define LNX_FACCESSAT     269    /* faccessat(dirfd, path, mode, flags) */
#define LNX_DUP3          292    /* dup3(oldfd, newfd, flags)：flags 装没事 */

/* ---- v1.73：对齐真 Linux x86-64 调用表 ----
 * 号段全部按 linux-libc-dev 的 asm/unistd_64.h 逐条核对（373 号）。
 * 只列行为不是 -ENOSYS 的号——没列的号走 default 分支回 -ENOSYS，
 * 和真 Linux 对没实现的号口径一致。 */
#define LNX_SCHED_YIELD   24     /* sched_yield()：单核让路，装没事 */
#define LNX_MSYNC         26     /* msync：内存就是唯一真相，装没事 */
#define LNX_MINCORE       27     /* mincore：全报驻留 */
#define LNX_CREAT         85     /* creat(path, mode) = open(O_WRONLY|O_CREAT|O_TRUNC) */
#define LNX_FSYNC         74     /* fsync：内存盘没有回写 */
#define LNX_FDATASYNC     75     /* fdatasync：同上 */
#define LNX_TRUNCATE      76     /* truncate(path, len)：MFS 无按位截断，装成功 */
#define LNX_FTRUNCATE     77     /* ftruncate(fd, len)：同上 */
#define LNX_FLOCK         73     /* flock：单进程无争用，装成功 */
#define LNX_FCHDIR        81     /* fchdir(fd)：fd 是打开过的，装成功 */
#define LNX_UMOUNT2       166    /* umount2：没有可卸载的东西，-EPERM */
#define LNX_MOUNT         165    /* mount：-EPERM（无 CAP_SYS_ADMIN 口径） */
#define LNX_PIVOT_ROOT    155    /* pivot_root：-EPERM */
#define LNX_CHROOT        161    /* chroot：-EPERM */
#define LNX_REBOOT        169    /* reboot：-EPERM */
#define LNX_SWAPON        167    /* swapon：-EPERM */
#define LNX_SWAPOFF       168    /* swapoff：-EPERM */
#define LNX_ACCT          163    /* acct：-EPERM */
#define LNX_IOPERM        173    /* ioperm：-EPERM */
#define LNX_IOPL          172    /* iopl：-EPERM */
#define LNX_SETHOSTNAME   170    /* sethostname：-EPERM */
#define LNX_SETDOMAINNAME 171    /* setdomainname：-EPERM */
#define LNX_SETTIMEOFDAY  164    /* settimeofday：时钟只读，-EPERM */
#define LNX_CLOCK_SETTIME 227    /* clock_settime：-EPERM */
#define LNX_ADJTIMEX      159    /* adjtimex：-EPERM */
#define LNX_CLOCK_ADJTIME 305    /* clock_adjtime：-EPERM */
#define LNX_PTRACE        101    /* ptrace：-EPERM */
#define LNX_SYSLOG        103    /* syslog：-EPERM */
#define LNX_SETNS         308    /* setns：-EPERM */
#define LNX_UNSHARE       272    /* unshare：-EPERM */
#define LNX_PROCESS_VM_READV  310 /* process_vm_readv：-EPERM */
#define LNX_PROCESS_VM_WRITEV 311 /* process_vm_writev：-EPERM */
#define LNX_KCMP          312    /* kcmp：-EPERM */
#define LNX_FANOTIFY_INIT 300    /* fanotify_init：-EPERM */
#define LNX_FANOTIFY_MARK 301    /* fanotify_mark：-EPERM */
#define LNX_TIME          201    /* time(t)：墙钟秒 */
#define LNX_CLOCK_GETRES  229    /* clock_getres：报 10ms 粒度 */
#define LNX_GETRLIMIT     97     /* getrlimit：全报无限 */
#define LNX_SETRLIMIT     160    /* setrlimit：装成功 */
#define LNX_TIMES         100    /* times：账本清零，回开机 tick */
#define LNX_GETRESUID     118    /* getresuid：三个身份一个样 */
#define LNX_GETRESGID     120    /* getresgid：同上 */
#define LNX_SETUID        105    /* setuid：单用户，装成功 */
#define LNX_SETGID        106    /* setgid：同上 */
#define LNX_SETREUID      113    /* setreuid：同上 */
#define LNX_SETREGID      114    /* setregid：同上 */
#define LNX_SETRESUID     117    /* setresuid：同上 */
#define LNX_SETRESGID     119    /* setresgid：同上 */
#define LNX_SETFSUID      122    /* setfsuid：同上 */
#define LNX_SETFSGID      123    /* setfsgid：同上 */
#define LNX_SETGROUPS     116    /* setgroups：同上 */
#define LNX_SETPGID       109    /* setpgid：单进程组，装成功 */
#define LNX_GETPGID       121    /* getpgid：回 pid */
#define LNX_GETPGRP       111    /* getpgrp：回 pid */
#define LNX_SETSID        112    /* setsid：回 pid */
#define LNX_GETSID        124    /* getsid：回 pid */
#define LNX_TKILL         200    /* tkill(tid, sig)：单线程按 kill 办 */
#define LNX_PAUSE         34     /* pause：等信号来了回 -EINTR */
#define LNX_RT_SIGPENDING 127    /* sigpending：掩码恒空 */
#define LNX_RT_SIGSUSPEND 130    /* sigsuspend：回 -EINTR */
#define LNX_RT_SIGTIMEDWAIT 128  /* sigtimedwait：回 -EINTR */
#define LNX_RT_SIGQUEUEINFO 129  /* sigqueueinfo：装成功 */
#define LNX_RT_TGSIGQUEUEINFO 297 /* rt_tgsigqueueinfo：装成功 */
#define LNX_GETITIMER     36     /* getitimer：没有间隔定时器，清零 */
#define LNX_SETITIMER     38     /* setitimer：装成功 */
#define LNX_ALARM         37     /* alarm：装成功（回 0 秒剩余） */
#define LNX_GETPRIORITY   140    /* getpriority：回 0 */
#define LNX_SETPRIORITY   141    /* setpriority：装成功 */
#define LNX_SCHED_SETAFFINITY   203 /* sched_setaffinity：装成功 */
#define LNX_SCHED_GETAFFINITY   204 /* sched_getaffinity：报 1 颗 CPU */
#define LNX_SCHED_SETPARAM      142 /* sched_setparam：装成功 */
#define LNX_SCHED_GETPARAM      143 /* sched_getparam：优先级 0 */
#define LNX_SCHED_SETSCHEDULER  144 /* sched_setscheduler：装成功 */
#define LNX_SCHED_GETSCHEDULER  145 /* sched_getscheduler：SCHED_OTHER */
#define LNX_SCHED_GET_PRIORITY_MAX 146 /* sched_get_priority_max：0 */
#define LNX_SCHED_GET_PRIORITY_MIN 147 /* sched_get_priority_min：0 */
#define LNX_SCHED_RR_GET_INTERVAL 148 /* sched_rr_get_interval：清零 */
#define LNX_CAPSET        126    /* capset：装成功 */
#define LNX_CAPGET        125    /* capget：能力账本清零 */
#define LNX_GETCPU        309    /* getcpu：单核报 0 */
#define LNX_PERSONALITY   135    /* personality：装成功 */
#define LNX_PRCTL         157    /* prctl：认 PR_SET/GET_NAME，其余装没事 */
#define LNX_STATFS        137    /* statfs：报 tmpfs 口径的假账本 */
#define LNX_FSTATFS       138    /* fstatfs：同上 */
#define LNX_UTIME         132    /* utime：MFS 不记时间戳，装成功 */
#define LNX_UTIMES        235    /* utimes：同上 */
#define LNX_FUTIMESAT     261    /* futimesat：同上 */
#define LNX_UTIMENSAT     280    /* utimensat：同上 */
#define LNX_FCHOWN        93     /* fchown：MFS 无属主，装成功 */
#define LNX_CHOWN         92     /* chown：存在性校验后装成功 */
#define LNX_LCHOWN        94     /* lchown：同上 */
#define LNX_FCHOWNAT      260    /* fchownat：dirfd 忽略，同上 */
#define LNX_GETDENTS      78     /* getdents：32 位目录项（老静态程序用） */
#define LNX_PREADV        295    /* preadv：定偏移散读 */
#define LNX_PWRITEV       296    /* pwritev：定偏移聚写 */
#define LNX_PREADV2       327    /* preadv2：flags 忽略，同 preadv */
#define LNX_PWRITEV2      328    /* pwritev2：同上 */
#define LNX_COPY_FILE_RANGE 326  /* copy_file_range：内核态搬字节 */
#define LNX_SENDMSG       46     /* sendmsg：按 iovec 聚发 */
#define LNX_RECVMSG       47     /* recvmsg：按 iovec 散收 */
#define LNX_SOCKETPAIR    53     /* socketpair：拿管道凑一对 */
#define LNX_SHUTDOWN      48     /* shutdown：单连接栈上装没事 */
#define LNX_FACCESSAT2    439    /* faccessat2：同 faccessat */
#define LNX_CLOSE_RANGE   436    /* close_range：装成功 */
#define LNX_MLOCK         149    /* mlock：没有换页，装成功 */
#define LNX_MLOCK2        325    /* mlock2：同上 */
#define LNX_MLOCKALL      151    /* mlockall：同上 */
#define LNX_MUNLOCK       150    /* munlock：同上 */
#define LNX_MUNLOCKALL    152    /* munlockall：同上 */
#define LNX_FALLOCATE     285    /* fallocate：空间本来就是虚的，装成功 */
#define LNX_UMASK         95     /* umask(mask)：进程级掩码，真记账 */
#define LNX_VFORK         58     /* vfork：没有共享地址空间的戏法，按 fork 办 */

/* ---- v1.67：epoll ----
 * 表 4 个实例 × 每实例 16 项。epfd 从 140 起（140..143），和
 * socket（100-103）、普通 fd 互不干扰。用户态 struct epoll_event
 * 是 packed 布局（glibc 实测反汇编证实）：events u32 在 +0，
 * data u64 在 +4，每项共 12 字节——填回 events 数组按 12 字节
 * 步长写，别按 16 字节对齐布局。 */
#define EPINST_N 4
#define EPEV_N   16
#define EPFD_BASE 140
static struct epinst {
    int inuse;
    struct { int inuse; int fd; u32 events; u64 data; } ev[EPEV_N];
} epinst[EPINST_N];

static int epfd_ok(u64 epfd) {
    return epfd >= EPFD_BASE && epfd < EPFD_BASE + EPINST_N &&
           epinst[epfd - EPFD_BASE].inuse;
}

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
/* v1.34：MSR 读写搬到 kernel.h 了（vm.c 开 EFER.NXE 也要用） */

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

/* v1.60 KPTI：白名单取址口——syscall 专用内核栈。exit 路径
 * （syscall_stub .exit_path → user_resume）在 shell 栈上跑，但保险
 * 起见把本栈也入影子白名单（supervisor-only，ring3 直接摸照样 #PF）。 */
u64 kpti_sysc_stack_addr(void) { return (u64)sysc_stack; }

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
    {   /* v1.89.54 [kn]：主进程 syscall 栈底金丝雀（抽查在 proc.c
         * proc_kn_audit，魔数两处保持一致） */
        for (int i = 0; i < 8; i++)
            sysc_stack[i] = 0xA1B2C3D4E5F60718ULL;
    }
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
    p->brk_max = 0x35F0000;      /* v1.71：用户区顶（0x3600000）下留 60KB 栈位 */
}

/* ---- v1.17：mmap 区（匿名映射）----
 * glibc 的 malloc 对大块内存（默认 >128KB）不走 brk 走 mmap。
 * 静态程序：链接在 0x400000 起，用户区下半段 0x200000~0x400000
 * 平时空着——正好当 mmap 区，从下往上 bump 分配。
 * 动态程序（v1.20）：mmap 区挪到高位 0x840000~0xBFF000——ld.so
 * 装在 0x800000，约 2.1MB 的 libc 由 ld.so mmap 进来，下半段装不下。 */
#define MMAP_BASE  0x200000UL
#define MMAP_TOP   0x3F0000UL       /* 离程序区（0x400000）留 64KB 保险 */
/* v1.76：静态大程序（links 4.8MB）的 malloc 大块全走 mmap，
 * 1.9MB 老区顶死——libpng 解内嵌字体就报 insufficient memory。
 * 静态程序 mmap 区挪到 16MB~32MB（显存映射区下方空地，15MB）；
 * brk 从程序尾往上长，实际用量远够不着 16MB，无冲突。 */
#define MMAP_STATIC_BASE 0x1000000UL
#define MMAP_STATIC_TOP  0x1FF0000UL
#define MMAP_DYN_BASE 0x840000UL    /* v1.20：动态程序的 mmap 区（ld.so 上面） */
#define MMAP_DYN_TOP  0xBFF000UL
#define FB_MAP_BASE  0x2000000UL    /* v1.76：/dev/fb0 显存映射固定区（8.3MB，brk 与栈之间） */
#define FB_MAP_TOP   0x3000000UL

static u64 jit_lo, jit_hi;          /* v1.87：JIT 代码池预约窗（见 do_mmap_reserve） */

/* v1.89.13：B 区 mmap 全局高水位。B 区是恒等映射（VA=PA），所有
 * 进程的同一段 VA 就是同一批物理 RAM——以前每个 exec 出来的新
 * 进程（posix_spawn 子、glxtest 等）mmap 区都从 0x8000000 重新
 * bump，而父进程（火狐）的 300MB 堆全在 B 区低位：子进程 ld.so
 * 的第一次 mmap 清零循环（do_mmap 逐字节写 0）直接抹在父进程
 * 活堆上，父子的 link_map/futex 字/路径串互相踩——e26 系三种
 * 表型（pf r13=NULL、ffload 停滞 futex 字被清、127 垃圾路径串）
 * 的统一根因。修法：记账全局化，新进程 mmap 区从全体进程已用
 * 最高位之上起步，分配和清零永远落在没人碰过的地盘。只增不减
 * （bump 语义本就无 munmap），进程退场不回收。 */
static u64 ub_mmap_hwm = 0;

void linuxabi_reset_mmap(void) {
    struct proc *p = (struct proc *)proc_cur();
    /* v1.89.49 [rm]：r2248_1 异常风暴 RIP=reset_mmap+0x72（写
     * p->mmap_base/mmap_top，rbx=proc 指针），CR2=垃圾指针——rbx 指向
     * 的 proc 已坏或已释放。入口打印 proc_cur() 指针与当前任务号，
     * 对照 [rp] 收尸记录定位坏指针来源（curp 陈旧/跨核竞态嫌疑）。 */
    serial_puts("[rm] p="); serial_puthex64((u64)p);
    serial_puts(" t="); serial_putint(sched_cur_task());
    serial_puts("\n");
    if (!p) return;
    if (linux_interp_base) {                 /* 动态程序：挪到高位区 */
        /* v1.79 M5：-m 1G 时动态程序 mmap 区上 B 区（128MB 以上，
         * 864MB）——火狐 RSS 300MB+ 全靠这里；-m 128M 老配置
         * vm_region_b_hi()=0，维持 0x840000 老区，零回归。 */
        u64 ubhi = vm_region_b_hi();
        if (ubhi) {
            /* v1.89.13：从全局高水位之上起步，不再归零重 bump */
            u64 b0 = 0x8000000UL;            /* B 区底（KASLR 窗口顶上） */
            if (ub_mmap_hwm > b0) b0 = ub_mmap_hwm;
            p->mmap_base = b0;
            p->mmap_top = ubhi;
            serial_puts("[mm] b="); serial_puthex64(b0); serial_puts("\n");
        } else {
            p->mmap_base = MMAP_DYN_BASE;
            p->mmap_top = MMAP_DYN_TOP;
        }
    } else {
        p->mmap_base = MMAP_STATIC_BASE;     /* v1.76：静态大程序要 15MB mmap 区 */
        p->mmap_top = MMAP_STATIC_TOP;
    }
    /* v1.80：mmap 区起点抬到程序镜像之上。B 区底 0x8000000 同时是
     * 动态程序的装载地址——不抬的话第一次 bump mmap 就从 0x8000000
     * 开始「清零」，把刚装好的程序文本/数据亲手抹掉 2.1MB（M5
     * linux6 页错误硬墙根因）。set_brk 已把 brk_cur 页对齐到镜像
     * 顶，两个调用方（linux_exec / proc_do_exec）都先设 brk 再进来，
     * 这里钳一把对所有路径都成立；brk 低于老 base 时不动，零回归。 */
    u64 img_end = p->brk_cur;                /* set_brk 里已按页对齐 */
    if (img_end > p->mmap_base) p->mmap_base = img_end;
    p->mmap_cur = p->mmap_base;
    jit_lo = jit_hi = 0;                     /* v1.87：换程序重发预约窗 */
}

/* v1.87：JIT 代码池预约窗。SpiderMonkey 启动要 mmap 0x7fc00000
 * （约 2GB）PROT_NONE|MAP_NORESERVE 代码池（ProcessExecutableMemory），
 * 物理内存装不下，真 Linux 也只留虚拟地址、按需提交。B 区顶划
 * 64MB 窗，返回基址即算成功；JIT 实际用量仅几 MB。整窗放宽为
 * 可写可执行（mprotect 是空桩，JIT 写完代码直接跳），常规 bump
 * 顶收到窗底，互不越界。每程序一窗，exec 时随 reset_mmap 归零。 */
#define JIT_RESERVE_MIN 0x1000000UL      /* ≥16MB 当预约（正常分配远小于此） */
#define JIT_WIN         0x4000000UL      /* 64MB 预约窗 */

static u64 do_mmap_reserve(u64 len) {
    struct proc *p = (struct proc *)proc_cur();
    u64 ubhi = vm_region_b_hi();
    if (!ubhi || jit_hi) return (u64)-12;    /* 非 B 区配置或已给过：照旧拒绝 */
    u64 base = ubhi - JIT_WIN;
    if (!p || base < p->mmap_cur) return (u64)-12;
    jit_lo = base;
    jit_hi = ubhi;
    p->mmap_top = base;                      /* 常规 bump 不再进窗 */
    vm_user_protect(base, JIT_WIN, 1, 1);    /* 可写可执行（宽松放行） */
    /* v1.89.32 决定性实验：热路径摘 printf（print_dec/print_hex 的
     * movabs 常量是 [sk] 命中源），只留串口镜像，看重启消不消失。 */
    serial_puts("[mm] r="); serial_puthex64(base);
    serial_puts(" want="); serial_puthex64(len); serial_puts("\n");
    return base;
}

static u64 do_mmap(u64 addr, u64 len) {
    struct proc *p = (struct proc *)proc_cur();
    u64 base = p ? p->mmap_base : MMAP_BASE;
    u64 top  = p ? p->mmap_top  : MMAP_TOP;
    u64 cur = p ? p->mmap_cur : base;
    if (len == 0) return (u64)-22;              /* -EINVAL */
    len = (len + 0xFFF) & ~0xFFFULL;            /* 按页对齐 */
    if (addr) {                                  /* 带地址：MAP_FIXED 语义 */
        if (addr < base || addr + len > top) {
            /* v1.90.x [mm] 失败探针（18:23 班）：OOM 案定谳用——失败请求
             * 的 addr/len/窗口边界一次看清（失败路径原先无声）。 */
            serial_puts("[mm]FX!"); serial_puthex64(addr);
            serial_putc_s('l'); serial_puthex64(len);
            serial_putc_s('b'); serial_puthex64(base);
            serial_putc_s('t'); serial_puthex64(top);
            serial_puts("\n");
            return (u64)-12;                     /* -ENOMEM */
        }
        /* v1.34：旧映射可能是 RO+X（如上一轮程序的 libc 页），
         * 内核直接写只读页会停机——先按区间解锁成 RW+NX 再清零。 */
        vm_user_reset_range(addr, len);
        for (u64 k = 0; k < len; k++) ((u8 *)addr)[k] = 0;
        /* v1.89.13：显式地址分配同样入账高水位，防后续 exec 子
         * 的 bump 区压到这块 */
        if (base >= UB_LO && addr + len > ub_mmap_hwm) ub_mmap_hwm = addr + len;
        return addr;
    }
    if (cur + len > top) {
        /* v1.87：装不下的大额匿名预约走 JIT 预约窗（见上） */
        if (len >= JIT_RESERVE_MIN) {
            u64 r = do_mmap_reserve(len);
            if ((long)r < 0) {
                /* v1.90.x [mm] 失败探针（18:23 班）：第二笔大额预约被拒
                 * 现行——jit_hi 已占或非 B 区配置，OOM 案头号嫌疑。 */
                serial_puts("[mm]RJ!"); serial_puthex64(len);
                serial_putc_s('o'); serial_puthex64(jit_lo);
                serial_putc_s('i'); serial_puthex64(jit_hi);
                serial_puts("\n");
            }
            return r;
        }
        /* v1.90.x [mm] 失败探针：bump 顶到窗底被拒现行。 */
        serial_puts("[mm]TP!"); serial_puthex64(len);
        serial_putc_s('c'); serial_puthex64(cur);
        serial_putc_s('t'); serial_puthex64(top);
        serial_puts("\n");
        return (u64)-12;
    }
    /* v1.89.13：B 区游标全局化——clone 线程抄走的是创建时刻的
     * mmap_cur（glibc spawn 助手线程实测照样 mmap，e26r3 串口
     * 两次 mmap 同址 0x1557b000 互踩），父子/线程各拿一份旧游标
     * 迟早撞车。B 区恒等映射下同 VA=同物理页，任何重叠都是互踩。
     * 分配前先对齐全局高水位，分配后回写，全员永不重叠。 */
    if (base >= UB_LO && ub_mmap_hwm > cur) cur = ub_mmap_hwm;
    u64 ret = cur;
    if (p) p->mmap_cur = cur + len;
    /* v1.89.13：B 区分配入账全局高水位（低区老区各进程独立记账
     * 即可，B 区恒等映射必须全局防重叠） */
    if (base >= UB_LO && ret + len > ub_mmap_hwm) ub_mmap_hwm = ret + len;
    vm_user_reset_range(ret, len);               /* v1.34：同上，bump 路径 */
    /* v1.89.32 决定性实验：摘 printf，只留串口镜像 */
    serial_puts("[mm] m="); serial_puthex64(ret);
    serial_puts(" len="); serial_puthex64(len); serial_puts("\n");
    for (u64 k = 0; k < len; k++) ((u8 *)ret)[k] = 0;
    /* v1.89.93 [wpf] 44 悬案写者陷阱：glibc 这个 2MB-4KB 大块（三轮
     * 火狐档各出现一次）里偏移 0x21000 页被写 0xffffffff，44 从
     * clone 到 futex 等待只隔几行——写者就在 42 继续跑的窗口里。
     * 清零后布 RO 陷阱，第一笔写留 RIP。 */
    if (len == 0x1FF000UL) vm_watch_arm(ret + 0x21000);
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

/* v1.89.21 探针：ld.so 自举重跑案（DT_RELR/RELA d_ptr 双重基址加算）。
 * exec interp 成功时登记 ld.so 入口与子进程 pid；sched.c 时钟中断
 * 每逢采到本子进程用户态 RIP 就打 [itick] 轨迹——正常一遍自举的
 * RIP 单调前进，若轨迹回卷到入口 = 自举被完整重跑（现场重放）。 */
volatile u64 g_interp_entry = 0;
volatile int g_interp_pid = -1;

/* ---- v1.25：真实 argv（busybox ls / 这类「程序名 + 参数」用）。
 * shell 填好 linux_argv/linux_argc 再调 linux_exec；用完清 0。
 * 不填就维持老行为：单参数 "minios-prog"。 */
const char *linux_argv[8];
int linux_argc = 0;

/* ---- v1.29：环境变量 ----
 * 内核侧环境块（名字/值各存一份，shell export 和 execve 捕获都写这里），
 * linux_stack_init 布栈时按真 Linux 布局铺成 envp 串数组。
 * glibc 的 getenv 不走 syscall——它直接读 _start 传进来的 envp，
 * 所以关键是「栈上 envp 指向真实内容」+ execve 时把父进程的
 * 环境块接住传下去。 */
#define ENV_MAX  16
#define ENV_NAME 64
#define ENV_VAL  192
/* 内核无 libc：自带两个最简字符串函数（freestanding） */
static int env_strncmp(const char *a, const char *b, int n) {
    for (int i = 0; i < n; i++) {
        if (a[i] != b[i]) return (unsigned char)a[i] < (unsigned char)b[i] ? -1 : 1;
        if (!a[i]) return 0;
    }
    return 0;
}
static void env_strncpy(char *dst, const char *src, int n) {
    int i = 0;
    for (; i < n - 1 && src[i]; i++) dst[i] = src[i];
    dst[i] = 0;
}
static struct { char name[ENV_NAME]; char val[ENV_VAL]; } kent[ENV_MAX];
static int kn = 0;

/* shell export 用：设/改一个变量（name 不带等号） */
void linux_env_set(const char *name, const char *val) {
    if (!name || !*name) return;
    int i;
    for (i = 0; i < kn; i++)
        if (env_strncmp(kent[i].name, name, ENV_NAME) == 0) break;
    if (i == kn) {
        if (kn >= ENV_MAX) return;               /* 满了就丢，不炸 */
        kn++;
    }
    env_strncpy(kent[i].name, name, ENV_NAME);
    env_strncpy(kent[i].val, val ? val : "", ENV_VAL);
}
const char *linux_env_get(const char *name) {
    for (int i = 0; i < kn; i++)
        if (env_strncmp(kent[i].name, name, ENV_NAME) == 0) return kent[i].val;
    return 0;
}
int linux_env_count(void) { return kn; }
const char *linux_env_name(int i) { return i >= 0 && i < kn ? kent[i].name : 0; }
const char *linux_env_val(int i)  { return i >= 0 && i < kn ? kent[i].val  : 0; }

/* execve 捕获：把用户态的 argv/envp 串抄进内核（必须在
 * proc_do_exec 清零用户区【之前】干，晚了就全是零页）。
 * envp==0 视为继承现状；argv==0 沿用 shell 的 linux_argv。 */
static char cap_argv[8][64];
static const char *cap_argv_p[8];
static int cap_argvn = -1;        /* -1 = 本次 execve 没捕获，沿用 linux_argv */

static void cap_str(char *dst, const char *us, int max) {
    int i = 0;
    if (us) { while (i < max - 1 && us[i]) { dst[i] = us[i]; i++; } }
    dst[i] = 0;
}
void linux_exec_capture(const char **uargv, const char **uenvp) {
    if (uargv) {
        cap_argvn = 0;
        for (int i = 0; i < 8 && uargv[i]; i++) {
            cap_str(cap_argv[i], uargv[i], 64);
            cap_argv_p[i] = cap_argv[i];
            cap_argvn++;
        }
    }
    if (uenvp) {
        kn = 0;                                   /* 真 execve：环境块整个换掉 */
        for (int i = 0; i < ENV_MAX && uenvp[i]; i++) {
            char tmp[ENV_NAME + ENV_VAL];
            cap_str(tmp, uenvp[i], sizeof tmp);
            char *eq = tmp;
            while (*eq && *eq != '=') eq++;
            if (*eq != '=') continue;             /* 没等号的串不收 */
            *eq = 0;
            linux_env_set(tmp, eq + 1);
        }
    }
}
/* proc_do_exec 用完清标记，防止下一次 exec 沿用上一次的捕获 */
void linux_exec_capture_reset(void) { cap_argvn = -1; }

/* v1.89.6 调试（e26h）：最近一次 linux_stack_init 落栈布局留痕 */
u64 dbg_init_rsp = 0, dbg_init_strbytes = 0;
int dbg_init_argc = 0, dbg_init_kn = 0;

u64 linux_stack_init(u64 entry, u64 phdr, u32 phnum) {
    u64 top = LINUX_STACK_TOP;

    /* v1.89.23 AT_PHDR 判别探针已除役（v1.89.24）：pffor16 四轮
     * phdr=0x1000040 全对，内核 auxv 无辜落档 knowledge.md；
     * 探针字节让位 [wfp] 写保护探针（vm.c）。 */

    /* v1.28：布局重排，修 PAGE FAULT 0x600000。
       旧版把 argv 字符串和 AT_RANDOM 种子放在 top-48..top，
       auxv 块却从 rsp 一直铺到 top，种子后半被 AT_EXECFN 项
       覆盖 → glibc 指针保护字 = argv 指针，exit 时 demangle
       出野指针跳进全零页。真 Linux 的布局是：字符串（含
       AT_RANDOM 字节）在栈顶，argc/argv/envp/auxv 块在字符串
       区【下面】，两者不重叠。这里照做：先量字符串区大小，
       从 top 向下留出字符串区，拷完字符串紧跟 16 字节种子，
       auxv 块放种子下面，rsp 指向块底。 */
    /* v1.29：argv 来源三选一——execve 捕获的 > shell 填的 > 默认名 */
    const char *prog = "minios-prog";
    const char *argv_src[8];
    int argc;
    if (cap_argvn > 0) {
        for (int i = 0; i < cap_argvn; i++) argv_src[i] = cap_argv_p[i];
        argc = cap_argvn;
        prog = 0;
    } else if (linux_argc > 0) {
        for (int i = 0; i < linux_argc; i++) argv_src[i] = linux_argv[i];
        argc = linux_argc;
        prog = 0;
    } else {
        argv_src[0] = prog;
        argc = 1;
    }
    if (argc < 1) argc = 1;

    /* 量字符串区：各 argv 串 + NUL，各环境串 + NUL，再加 AT_RANDOM 的 16 字节 */
    u64 strbytes = 16;
    for (int i = 0; i < argc; i++) {
        const char *s = argv_src[i];
        while (*s) { strbytes++; s++; }
        strbytes++;                      /* NUL */
    }
    for (int i = 0; i < kn; i++) {       /* v1.29：环境串 "NAME=VALUE" */
        strbytes += 2;                   /* '=' + NUL */
        const char *s = kent[i].name;
        while (*s) { strbytes++; s++; }
        s = kent[i].val;
        while (*s) { strbytes++; s++; }
    }

    /* 从 top-strbytes 起向上拷 argv 字符串，再拷环境串，紧跟 16 字节种子 */
    char *cur = (char *)(top - strbytes);
    u64 argv_ptrs[8];
    for (int i = 0; i < argc; i++) {
        const char *src = argv_src[i];
        argv_ptrs[i] = (u64)cur;
        while (*src) *cur++ = *src++;
        *cur++ = 0;
    }
    u64 envp_ptrs[ENV_MAX];
    for (int i = 0; i < kn; i++) {       /* v1.29：环境串真内容 */
        envp_ptrs[i] = (u64)cur;
        const char *s = kent[i].name;
        while (*s) *cur++ = *s++;
        *cur++ = '=';
        s = kent[i].val;
        while (*s) *cur++ = *s++;
        *cur++ = 0;
    }
    u8 *rnd = (u8 *)cur;
    for (int i = 0; i < 16; i++) rnd[i] = (u8)(0x9E + i * 7);
    cur += 16;
    u64 rndp = (u64)rnd;

    /* auxv 键值对（key, value），AT_NULL 结尾 */
    u64 aux[][2] = {
        {3, phdr},        /* AT_PHDR   程序头在哪 */
        {4, 56},          /* AT_PHENT  每项大小 */
        {5, phnum},       /* AT_PHNUM  几项 */
        {6, 4096},        /* AT_PAGESZ */
        {7, linux_interp_base},   /* AT_BASE  ld.so 装在哪（静态为 0，glibc 不看） */
        {9, linux_prog_entry ? linux_prog_entry : entry},  /* AT_ENTRY 程序入口 */
        {11, (u64)user_current_uid()}, {12, (u64)user_current_uid()},
        {13, (u64)user_current_uid()}, {14, (u64)user_current_uid()},  /* uid/euid/gid/egid */
        {17, 100},        /* AT_CLKTCK 时钟滴答（sysconf 用） */
        {23, 0},          /* AT_SECURE 非安全模式 */
        {25, rndp},       /* AT_RANDOM 金丝雀种子 */
        {31, argv_ptrs[0]},  /* AT_EXECFN 程序名 */
        {0, 0},           /* AT_NULL   结束 */
    };
    int naux = sizeof(aux) / sizeof(aux[0]);

    /* argc + argv[argc+1] + envp[nenv+1] + auxv（v1.25：argc 可变）；
       v1.28：块底对齐 16，块顶紧贴种子，不再越界到字符串区；
       v1.29：envp 填真内容（内核环境块 → 栈上字符串区） */
    u64 need = 8 + (u64)(argc + 1) * 8 + (u64)(kn + 1) * 8 + (u64)naux * 16;
    /* v1.29 修复：块必须垫在字符串区【下面】。原来 rsp = cur - need
     * （cur=栈顶），need 远大于 strbytes，auxv 块直接把刚写好的
     * argv/envp 字符串和 AT_RANDOM 种子盖掉——指针全指向块内垃圾，
     * getenv 永远 (null)、argv[1] 判型失灵。v1.28 没炸纯属运气：
     * 金丝雀是垃圾也能用，hello 程序不读 argv。 */
    u64 rsp = ((u64)cur - (u64)strbytes - need) & ~0xFULL;
    /* v1.89.44 [lsi] 布栈回显：r0059 r1 GP 风暴址在 linux_stack_init
     * 写 auxv 一带（mov %rax,0x0(%rbp) 非规范地址写）——落笔前先
     * 回显 rsp/cur/need，非规范栈指针当场可见。 */
    serial_puts("[lsi] rsp="); serial_puthex64(rsp);
    serial_puts(" cur="); serial_puthex64((u64)cur);
    serial_puts(" need="); serial_puthex64(need);
    serial_puts("\n");
    u64 *p = (u64 *)rsp;
    *p++ = (u64)argc;         /* argc */
    for (int i = 0; i < argc; i++) *p++ = argv_ptrs[i];
    *p++ = 0;                 /* argv 结尾 */
    for (int i = 0; i < kn; i++) *p++ = envp_ptrs[i];
    *p++ = 0;                 /* envp 结尾 */
    for (int i = 0; i < naux; i++) { *p++ = aux[i][0]; *p++ = aux[i][1]; }
    /* v1.89.6 调试（e26h）：glxtest ld.so process_envvars 读到 envp
     * 野指针 0xF2 案——落栈后立刻回读整块留串口，对照故障时的
     * 同一块，区分「内核写错」和「落栈后被人改」。 */
    dbg_init_rsp = rsp; dbg_init_argc = argc;
    dbg_init_kn = kn; dbg_init_strbytes = strbytes;
    {
        const volatile u64 *q = (const volatile u64 *)rsp;
        for (int i = 0; i < 40; i++) {
            if (rsp + (u64)i * 8 >= (u64)cur) break;
            serial_puthex64(q[i]); serial_puts("\n");
        }
    }
    return rsp;
}

/* ---- v1.13：glibc 程序一键启动（装载后调用） ----
 * v1.18：先登记主进程（42 号），brk/mmap 归到它名下。 */
void linux_exec(u64 entry, u64 brk_start, u64 phdr, u32 phnum) {
    termios_reset();     /* v1.31：每个程序从默认 cooked 模式开始，
                          * 上一个程序忘恢复 termios 也不污染下一个 */
    proc_create_main();
    /* v1.29：shell 用 sched_hold(1) 包住整条命令防回显插行，但前台
     * 程序要 fork 子进程——调度器被封着子进程永远排不上队（linux11
     * 挂死根因）。上 CPU 前解除封锁，回 shell 后 shell 自己会 hold(0)。 */
    sched_hold_release();
    linuxabi_set_brk(brk_start);
    linuxabi_reset_mmap();
    u64 sp = linux_stack_init(entry, phdr, phnum);
    kpti_walk_dump(kpti_ucr3, 0x4021000UL, "eu"); /* v1.91.5 诊断：进用户前查影子 */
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
/* v1.68：bind 记下的本地端口（大端原样），getsockname 抄回去用 */
static u16 sock_bind_port[4];

/* ---- v1.78：UDP socket（musl 常规 UDP 路径的地基）----
 * 此前 LNX_SOCKET 只放行 SOCK_STREAM，musl getaddrinfo 第一步
 * socket(AF_INET, SOCK_DGRAM, 0) 就回 -EAFNOSUPPORT，DNS 只能走
 * 500 号后门。底子其实都在：net_udp_send（DHCP/DNS 在用）、
 * 收包路径已认 UDP（只喂内部 handler）。这里补四件接线：
 * ①socket 放行 SOCK_DGRAM；②每槽一个收包环（按本地端口分号）；
 * ③sendto 按目的地址发（net_udp_send_to）；④recvfrom 从环里取。
 * musl 的 type 带 SOCK_CLOEXEC(0x80000)/SOCK_NONBLOCK(0x800) 高位
 * 旗，判断只看低 8 位。 */
#define UDP_RING_N   8
#define UDP_PKT_MAX  1024
static u8 sock_type[4];              /* 0=空 1=TCP 2=UDP */
static struct {
    u16 sport;                       /* 本地端口（主机序），0=未定 */
    u16 rd, wr;                      /* 收包环读写指针（包计数） */
    u8  connected;                   /* connect 过：sendto 可省地址 */
    u32 dip;                         /* connect 记的目的 IP（主机序） */
    u16 dport;                       /* connect 记的目的端口（主机序） */
    u32 rip[UDP_RING_N]; u16 rport[UDP_RING_N]; u16 rlen[UDP_RING_N];
    u8  buf[UDP_RING_N][UDP_PKT_MAX];
} udp_sock[4];

/* net.c 收到 UDP 报文按目标端口投递进来（网络收包路径调用） */
void sock_udp_deliver(u16 sport, u16 dport, u32 src_ip, u16 src_port,
                      const u8 *p, u16 n) {
    for (int i = 0; i < 4; i++) {
        if (!sock_open[i] || sock_type[i] != 2) continue;
        if (udp_sock[i].sport != dport || n > UDP_PKT_MAX) continue;
        int w = udp_sock[i].wr, nxt = (w + 1) % UDP_RING_N;
        if (nxt == udp_sock[i].rd) return;        /* 环满：丢最不坏的 */
        udp_sock[i].rip[w] = src_ip;
        udp_sock[i].rport[w] = src_port;
        udp_sock[i].rlen[w] = n;
        for (u16 k = 0; k < n; k++) udp_sock[i].buf[w][k] = p[k];
        udp_sock[i].wr = nxt;
        return;
    }
}

/* ---- v1.69：futex 等待队列 ----
 * WAIT 的人在这里挂号（uaddr + 任务号），WAKE 按地址点名。
 * 一表 16 格够用：pthread 场景同时睡的也就一两个。每个任务
 * 最多挂一次号（挂号/销号都成对出现在 WAIT 的进出路径上）。 */
#define FUTEX_Q_N 16
static struct {
    u64 addr;
    int slot;
    int used;
    u32 dl;                              /* v1.91.9：截止 tick（0=无限等） */
} futex_q[FUTEX_Q_N];

static void futex_q_add(u64 addr, int slot, u32 dl) {
    for (int i = 0; i < FUTEX_Q_N; i++) {
        if (futex_q[i].used && futex_q[i].slot == slot) {
            futex_q[i].addr = addr;      /* 同任务重复 WAIT：改地址即可 */
            futex_q[i].dl = dl;
            return;
        }
    }
    for (int i = 0; i < FUTEX_Q_N; i++) {
        if (!futex_q[i].used) {
            futex_q[i].used = 1;
            futex_q[i].addr = addr;
            futex_q[i].slot = slot;
            futex_q[i].dl = dl;
            return;
        }
    }
}

static void futex_q_del(int slot) {
    for (int i = 0; i < FUTEX_Q_N; i++)
        if (futex_q[i].used && futex_q[i].slot == slot) futex_q[i].used = 0;
}

/* v1.91.9：时钟 tick 扫描 futex_q——超时挂号到期就点名唤醒等待者
 * （44 案「WAIT 超时被丢成无限等」修复的唤醒腿）。等待者醒后自查
 * 截止回 -ETIMEDOUT 并销号；这里只管叫醒，清 dl 防逐 tick 重复点名。
 * core0 时钟 tick 独家调用（sys_ticks 同源，无跨核账目问题）。 */
void futex_q_tick(void) {
    for (int i = 0; i < FUTEX_Q_N; i++) {
        if (!futex_q[i].used || !futex_q[i].dl) continue;
        if ((long)(sys_ticks - (u64)futex_q[i].dl) >= 0) {
            futex_q[i].dl = 0;
            sched_wake_slot(futex_q[i].slot);
        }
    }
}

/* v1.89.47：任务退场/收尸时清它的全部 futex_q 挂号。
 * 缺口机制（r122153 判读）：futex_q_del 只在 futex 系统调用路径
 * （被叫醒/EINTR/值变）被调；任务从信号了断、kill、主进程收全家
 * 等异常路径退场时挂号永不清——陈旧条目 (addr=旧地址, slot=槽号)
 * 留在队列里，之后任何同地址 WAKE 都会 sched_wake_slot(槽号)：
 * 槽位已复用就叫醒错误任务，未复用就对已死任务做无谓唤醒。
 * 收尸循环（sched.c）统一调本函数销账。 */
void futex_q_purge_slot(int slot) {
    for (int i = 0; i < FUTEX_Q_N; i++)
        if (futex_q[i].used && futex_q[i].slot == slot) futex_q[i].used = 0;
}

/* v1.69：唤醒在 uaddr 上排队的至多 n 个等待者（线程退场清
 * tid 指针后调，futex WAKE 系统调用也调）。返回唤醒个数。 */
int futex_wake_addr(u64 uaddr, int n) {
    int woken = 0;
    if (n <= 0) n = 1;
    for (int i = 0; i < FUTEX_Q_N && woken < n; i++) {
        if (futex_q[i].used && futex_q[i].addr == uaddr) {
            sched_wake_slot(futex_q[i].slot);
            futex_q[i].used = 0;
            woken++;
        }
    }
    /* v1.89.27 [fk] 全轨迹探针：WAKE 此前零留痕，「缺唤醒者」假说
     * 对账缺口——hit=0 即 WAKE 扑空（队列里没人等这个地址）。 */
    serial_puts("[fk] t="); serial_putint(sched_cur_task());
    serial_puts(" u="); serial_puthex64(uaddr);
    serial_puts(" n="); serial_putint(n);
    serial_puts(" hit="); serial_putint(woken); serial_puts("\n");
    return woken;
}

/* ---- v1.68：eventfd / timerfd 小表 ----
 * fd 从 120 起（120..139），跟 socket（100-103）、epoll（140-143）
 * 互不干扰。eventfd 就是个内核计数器：write 把 u64 累加上去，
 * read 取走并清零——计数器 >0 就是「有货」，线程间通知全靠它。
 * timerfd 是「到点了的闹钟」：settime 定绝对到期 tick（免加时钟
 * 钩子，读现成的 sys_ticks），到期次数攒在 pending 里，read 取走。
 * 周期闹钟每轮到期把 expire 往后挪一个周期；一次性闹钟到期即解除。 */
#define EVT_BASE 120
#define EVT_N    20
static struct {
    int inuse;
    int is_timer;        /* 0=eventfd 1=timerfd */
    u64 count;           /* eventfd：当前计数 */
    int armed;           /* timerfd：闹钟上着没 */
    u64 expire;          /* timerfd：绝对到期 tick（sys_ticks 口径） */
    u64 period;          /* timerfd：周期 tick（0=一次性） */
    u64 pending;         /* timerfd：攒着的到期次数 */
} evtfd[EVT_N];

/* 到期的账补齐：poll/epoll/read 前都先过一遍，看 sys_ticks 追上没 */
static void evtfd_catchup(int i) {
    if (!evtfd[i].inuse || !evtfd[i].is_timer || !evtfd[i].armed) return;
    while ((long)(sys_ticks - evtfd[i].expire) >= 0) {
        evtfd[i].pending++;
        if (evtfd[i].period) evtfd[i].expire += evtfd[i].period;
        else { evtfd[i].armed = 0; break; }   /* 一次性：响完就撤 */
    }
}

/* ---- v1.68：统一就绪判断（poll/select/epoll 三家共用）----
 * socket：有数据可收、对方已挂，或监听着且门口有客；
 * eventfd：计数 >0；timerfd：攒了到期次数；
 * 其余交给 vfs（管道读端有货或 EOF，非管道读端恒就绪）。 */
static int fd_ready(int fd) {
    /* v1.76：控制台有键才就绪——以前恒「就绪」，select 空转；
     * links 这类 select 主循环的程序靠它睡到按键或超时。 */
    if (fd >= 0 && fd <= 2 && vfs_console_fd(fd)) return kbd_avail();
    if (fd >= 100 && fd < 104) {
        if (!sock_open[fd - 100]) return 0;
        /* v1.78：UDP 看收包环；TCP 维持原判断 */
        if (sock_type[fd - 100] == 2)
            return udp_sock[fd - 100].rd != udp_sock[fd - 100].wr;
        return tcp_ready() || tcp_accept_pending();
    }
    if (fd >= EVT_BASE && fd < EVT_BASE + EVT_N) {
        int i = fd - EVT_BASE;
        if (!evtfd[i].inuse) return 0;
        if (evtfd[i].is_timer) { evtfd_catchup(i); return evtfd[i].pending > 0; }
        return evtfd[i].count > 0;
    }
    return vfs_pipe_ready(fd);
}

/* v1.77：写就绪判断——此前 poll/select 家族只报读就绪，
 * socket 的写就绪复用 tcp_ready（纯读语义），连接刚建立时
 * 恒不就绪，links 这类「select 等可写才发请求」的程序永远
 * 发不出数据（宿主见连接零数据）。 */
static int fd_ready_write(int fd) {
    if (fd >= 100 && fd < 104) {
        if (!sock_open[fd - 100]) return 0;
        if (sock_type[fd - 100] == 2) return 1;   /* UDP 无连接，恒可写 */
        return tcp_writable();
    }
    return 1;    /* 控制台/eventfd/管道：保守恒可写 */
}

/* v1.78：UDP socket 收包核心——从槽的收包环取一包，addr/addrlen
 * 给了就抄回源地址（sockaddr_in）。返回包长，500 tick 没货 -11。
 * recvfrom 和 recvmsg 共用（musl res_msend 收 DNS 回包走 recvmsg）。 */
static i64 udp_sock_recv_core(int s, u8 *buf, u32 blen, u64 addr_out, u64 addrlen_out) {
    u64 start = sys_ticks;
    for (;;) {
        net_poll();
        int rd = udp_sock[s].rd;
        if (rd != udp_sock[s].wr) {
            u16 n = udp_sock[s].rlen[rd];
            if (n > blen) n = (u16)blen;
            for (u16 k = 0; k < n; k++) buf[k] = udp_sock[s].buf[rd][k];
            if (addr_out && addrlen_out >= 16) {
                u8 *out = (u8 *)addr_out;
                u32 sip = udp_sock[s].rip[rd];
                u16 sp = udp_sock[s].rport[rd];
                out[0] = 2; out[1] = 0;     /* AF_INET 小端 */
                out[2] = (u8)(sp >> 8); out[3] = (u8)sp;
                out[4] = (u8)(sip >> 24); out[5] = (u8)(sip >> 16);
                out[6] = (u8)(sip >> 8);  out[7] = (u8)sip;
                *(u32 *)addrlen_out = 16;
            }
            udp_sock[s].rd = (rd + 1) % UDP_RING_N;
            return n;
        }
        if ((i64)(sys_ticks - start) >= 500) return -11;
        sched_hold(1); sched_hold(0);       /* 让出 CPU 等收包 */
    }
}

static u64 syscall_dispatch(u64 nr, u64 a1, u64 a2, u64 a3, u64 a4, u64 *frame) {
    switch (nr) {
    case LNX_WRITE:
        /* v1.68：fd 120-139 是 eventfd/timerfd——write 累加计数器
           （timerfd 不收 write，回 -EINVAL）。 */
        if (a1 >= EVT_BASE && a1 < EVT_BASE + EVT_N) {
            int i = a1 - EVT_BASE;
            if (!evtfd[i].inuse || evtfd[i].is_timer) return (u64)-22;
            if (a3 < 8) return (u64)-22;      /* 不够放一个 u64 */
            u64 v = *(u64 *)a2;
            if (v == 0) return (u64)-22;      /* Linux 语义：加 0 报 EINVAL */
            evtfd[i].count += v;
            return 8;
        }
        /* v1.21：fd 100-103 是 socket——write 到网络 = tcp_send。
           成功按 Linux 语义返回写入字节数。
           v1.78：UDP 槽 write 只支持 connect 过对端的（少见，走
           sendto 同一条路）；没对端回 -1。 */
        if (a1 >= 100 && a1 < 104) {
            int s = sock_slot((int)a1);
            if (s < 0) return (u64)-9;               /* -EBADF */
            if (sock_type[s] == 2) {
                if (!udp_sock[s].connected) return (u64)-1;
                u8 ipb[4] = { (u8)(udp_sock[s].dip >> 24),
                              (u8)(udp_sock[s].dip >> 16),
                              (u8)(udp_sock[s].dip >> 8),
                              (u8)udp_sock[s].dip };
                if (!udp_sock[s].sport) udp_sock[s].sport = (u16)(40000 + s);
                net_udp_send_to(ipb, udp_sock[s].sport, udp_sock[s].dport,
                                (const u8 *)a2, (u32)a3);
                return a3;
            }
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
        /* v1.67：线程的 exit(60) 只退自己（glibc 线程收尾走它），
         * tid 指针清零唤醒 join 的人；进程档案槽由调度器收尸释放。 */
        if (proc_cur() && ((struct proc *)proc_cur())->is_thread)
            proc_thread_exit((int)a1);       /* noreturn */
        /* exit_group 或主进程/子进程的 exit：老路 */
        if (proc_cur_is_main()) {
            /* v1.89.2：主进程退场留串口痕（火狐静默退场排查） */
            serial_puts("[exit] main code="); serial_putint((int)a1);
            serial_puts("\n");
            proc_kill_threads();             /* v1.67：先把全家线程收掉 */
            vfs_proc_exit((struct proc *)proc_cur());
            user_exit_code = (int)a1;
            return SYSC_EXIT_MAGIC;
        }
        proc_child_exit((int)a1);        /* noreturn */
        return 0;
    case LNX_EXIT_GROUP:
        /* exit_group(code)：主进程走「回 shell」老路；子进程变僵尸等
           wait 来收（v1.18），调度器下个 tick 收尸。
           v1.19：退场前把 fd 表还掉（MFS 文件记录引用数 -1）。 */
        if (proc_cur_is_main()) {
            /* v1.89.2：主进程退场留串口痕（火狐静默退场排查） */
            serial_puts("[exit] main code="); serial_putint((int)a1);
            serial_puts("\n");
            proc_kill_threads();             /* v1.67：先把全家线程收掉 */
            vfs_proc_exit((struct proc *)proc_cur());
            user_exit_code = (int)a1;
            return SYSC_EXIT_MAGIC;
        }
        proc_child_exit((int)a1);        /* noreturn */
        return 0;
    case LNX_READ:
        /* v1.68：fd 120-139 是 eventfd/timerfd——read 取走计数/
           到期次数（各 8 字节），没货回 -EAGAIN 让程序重试。 */
        if (a1 >= EVT_BASE && a1 < EVT_BASE + EVT_N) {
            int i = a1 - EVT_BASE;
            if (!evtfd[i].inuse) return (u64)-9;
            if (a3 < 8) return (u64)-22;
            if (evtfd[i].is_timer) evtfd_catchup(i);
            u64 v = evtfd[i].is_timer ? evtfd[i].pending : evtfd[i].count;
            if (v == 0) return (u64)-11;      /* -EAGAIN：还没货 */
            *(u64 *)a2 = v;
            if (evtfd[i].is_timer) evtfd[i].pending = 0;
            else                   evtfd[i].count = 0;
            return 8;
        }
        /* v1.21：fd 100-103 是 socket——read 从网络收 = tcp_recv。
           >0 收到字节数；0 = 对方关连接（EOF）；-1 超时翻成
           -EAGAIN(-11)，glibc 的阻塞 read 会自己重试。 */
        if (a1 >= 100 && a1 < 104) {
            if (sock_slot((int)a1) < 0) return (u64)-9;
            int r = tcp_recv((u8 *)a2, (u32)a3, 500);
            if (r > 0) return (u64)r;
            if (r == 0) return 0;
            return (u64)-11;
        }
        /* v1.17：read(0) 从键盘读；v1.31 起 termios 接管行为——
           ICANON（默认）：整行模式，回车结束，退格可改（原 v1.17 行为）；
           ICANON 关：逐字符直读，收到 1 个就返回（VMIN 简化为 1..n）；
           ECHO 关：按键不回显（密码场景）；
           ISIG（默认开）：Ctrl+C(3) 产生 SIGINT 走 v1.30 信号机制，
           有 handler 挂起待投递并立刻结束本次 read（回边界投递），
           无 handler 走致命路了断。
           syscall 进内核时 IF=0（FMASK 清的），键盘中断进不来——
           先 sti 开中断再轮询队列，返回前 cli 恢复。
           ↑/↓ 在队列里是 1/2，不是可打印字符，丢弃。 */
        if (a1 == 0) {
            u64 n = 0;
            char *buf = (char *)a2;
            if (a3 == 0) return 0;
            int canon = termios_canon();
            int echo = termios_echo();
            for (;;) {
                int c;
                asm volatile("sti");
                while ((c = kbd_getchar()) < 0) { }
                asm volatile("cli");
                if (c == 1 || c == 2) continue;          /* 方向键，忽略 */
                if (c == 3 && termios_isig()) {          /* Ctrl+C → SIGINT */
                    struct proc *p = (struct proc *)proc_cur();
                    if (p) proc_do_kill((u64)p->pid, 2);
                    break;      /* 有 handler：回 syscall 边界投递；无：致命 */
                }
                if (!canon) {
                    /* 非规范：不等回车，来一个交一个（VMIN=0/VTIME>0
                     * 的超时读未实现，按 VMIN=1 处理，文档口径） */
                    buf[n++] = (char)c;
                    if (echo) {
                        sched_hold(1); console_putc((char)c); sched_hold(0);
                    }
                    break;
                }
                if (c == '\n') {
                    buf[n++] = '\n';
                    if (echo) { sched_hold(1); console_putc('\n'); sched_hold(0); }
                    break;
                }
                if (c == '\b' || c == 127) {             /* 退格 */
                    if (n) {
                        n--;
                        if (echo) {
                            sched_hold(1);
                            console_putc('\b'); console_putc(' '); console_putc('\b');
                            sched_hold(0);
                        }
                    }
                    continue;
                }
                if (c >= 32 && c < 127 && n < a3) {      /* 可打印字符 */
                    buf[n++] = (char)c;
                    if (echo) {
                        sched_hold(1); console_putc((char)c); sched_hold(0);
                    }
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
        /* v1.75：真登记——glibc 每个线程建线程时报链头，线程
         * 退场时内核代走链清算（proc.c proc_robust_release）。
         * len 校验按真 Linux：sizeof(struct robust_list_head)=24。 */
        if (a2 != 24) return (u64)-22;
        {
            struct proc *p = (struct proc *)proc_cur();
            if (!p) return 0;
            p->robust_head = a1;
            p->robust_len = a2;
            return 0;
        }
    case LNX_GET_ROBUST_LIST:
        /* v1.75：get_robust_list(pid, head_ptr, len_ptr)——只认
         * 当前进程（pid=0），别人的账不给看（-EPERM 口径）。 */
        {
            struct proc *p = (struct proc *)proc_cur();
            if (!p) return (u64)-22;
            if ((int)a1 != 0 && (int)a1 != p->pid) return (u64)-1;  /* -EPERM */
            if (a2) *(u64 *)a2 = p->robust_head;
            if (a3) *(u64 *)a3 = p->robust_len;
            return 0;
        }
    case LNX_MPROTECT:
        return 0;                            /* 改页保护：整段页表权限一样，装没事 */
    /* ---- v1.75：inotify 三件套 + memfd_create（山③火狐地基）---- */
    case LNX_INOTIFY_INIT:
    case LNX_INOTIFY_INIT1:
        /* inotify_init()/init1(flags)：领监听 fd。flags 装没事
         * （非阻塞语义天然成立：read 没事件回 -EAGAIN）。 */
        return (u64)vfs_inotify_init();
    case LNX_INOTIFY_ADD_WATCH:
        /* inotify_add_watch(fd, path, mask)：路径存在就发 wd。
         * mask 装没事——MFS 没有改动钩子，事件暂不产。 */
        return (u64)vfs_inotify_add_watch((int)a1, (const char *)a2);
    case LNX_INOTIFY_RM_WATCH:
        return (u64)vfs_inotify_rm_watch((int)a1, (int)a2);
    case LNX_MEMFD_CREATE:
        /* memfd_create(name, flags)：匿名内存文件 fd，WebRender
         * 共享内存的进门砖。name/flags 装没事。 */
        return (u64)vfs_memfd_create();
    case LNX_PRLIMIT64: {
        /* prlimit64(pid, res, new, old)：查询按资源报——RLIMIT_STACK(3)
           报 512KB（v1.67 教训：glibc 拿它当 pthread 默认栈大小），
           其余全无限（glibc 的 getrlimit(RLIMIT_NOFILE) 先走这，
           报无限才对）。设置装没事。 */
        if (a3) return 0;
        if (a4) {
            if (a2 == 3) { *(u64 *)a4 = 512 * 1024; *((u64 *)a4 + 1) = ~0ULL; }
            else { *(u64 *)a4 = ~0ULL; *((u64 *)a4 + 1) = ~0ULL; }
        }
        return 0;
    }
    case LNX_MMAP:
        /* v1.17：真 mmap（匿名映射）。glibc 的 malloc 对大块内存
           （默认 >128KB）走 mmap——以前返回 -ENOSYS，大块直接失败。
           MAP_PRIVATE|MAP_ANONYMOUS 从 mmap 区 bump 分配并清零。
           v1.20：文件映射（fd 有效且非匿名）——ld.so 加载动态库
           全靠它：先 mmap 整个文件读头，再按段 MAP_FIXED 盖上去。
           做法从简：分配清零后把文件内容从偏移处读进映射区，
           效果等同（我们没有页保护，写映射就是写内存）。 */
        if (a4 & 0x20) {                     /* MAP_ANONYMOUS */
            /* v1.88：无 MAP_FIXED 时 addr 只是提示地址。SpiderMonkey
             * JIT 预约带随机提示（hint≈随机&掩码，几乎必非零），
             * 照旧当 FIXED 处理会在 addr+2GB>top 处直接 -ENOMEM，
             * 永远到不了 do_mmap_reserve 预约窗（e21 实测踩坑）。 */
            if (!(a4 & 0x10)) return do_mmap(0, a2);
            return do_mmap(a1, a2);
        }
        {
            u64 fd = frame[7];               /* 第 5 参：用户 r8（fd） */
            u64 off = frame[6];              /* 第 6 参：用户 r9（文件偏移） */
            /* v1.74：真 Linux 语义——mmap 文件偏移必须页对齐，
             * 非对齐返回 -EINVAL（glibc __mmap64 用户态也拦，
             * 这里管住走裸系统调用的程序）。 */
            if (off & 0xFFFULL) return (u64)-22;
            /* v1.76：/dev/fb0 映射——显存不在 RAM 里，PTE 直接
             * 指到 VBE 帧缓冲物理页，用户写 = 上屏。静态程序 mmap
             * 区（0x200000~0x3F0000）装不下 8.3MB 显存，划专用
             * 固定区 FB_MAP_BASE（32MB 处，brk 顶和栈之间空地）。 */
            {
                u32 fphys, fw, fh, fp, fsz;
                if (vfs_fb_info((int)fd, &fphys, &fw, &fh, &fp, &fsz) == 0 && fphys) {
                    u64 len = (a2 + 0xFFFUL) & ~0xFFFUL;
                    if (FB_MAP_BASE + len > FB_MAP_TOP) return (u64)-27;  /* -EFBIG */
                    vm_user_reset_range(FB_MAP_BASE, len);
                    vm_user_remap_phys(FB_MAP_BASE, len, (u64)fphys + off);
                    return FB_MAP_BASE;
                }
            }
            /* v1.75：memfd 共享映射——用户 VA 的 PTE 直接指到
             * memfd 池物理页，fd 读写和内存读写同一份字节
             * （WebRender 的 shm 路径就靠这个语义）。 */
            {
                u64 mbase = vfs_memfd_phys((int)fd);
                if (mbase) {
                    u64 ret = do_mmap(a1, a2);
                    if ((long)ret < 0) return ret;
                    vm_user_remap_phys(ret, a2, mbase + off);
                    return ret;
                }
            }
            u64 ret = do_mmap(a1, a2);       /* 分配（清零） */
            if ((long)ret < 0) return ret;
            if (vfs_pread((int)fd, (void *)ret, (u32)a2, off) < 0)
                return (u64)-9;              /* -EBADF：读不出来 */
            /* v1.34：按 prot 上 W^X 锁——PROT_EXEC(4) 的映射只读
               可执行，其余可写禁执行。ld.so 映射 libc 全靠这。 */
            vm_user_protect(ret, a2, (int)(a3 & 4), (int)(a3 & 2));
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
    case LNX_RT_SIGACTION: {
        /* v1.30：sigaction(sig, act, oact, sigsetsize)——装用户
         * handler。glibc 的 struct sigaction 前 4 格：
         * handler/flags/restorer/mask。x86-64 上 glibc 总是带
         * SA_RESTORER（内核没有自己的 sigreturn 蹦床），没带的
         * 用户 handler 报 -EINVAL。SIGKILL/SIGSTOP 不可捕获。 */
        struct proc *p = (struct proc *)proc_cur();
        if (!p) return 0;                    /* 裸程序：维持装没事 */
        if (a1 >= 32 || a1 == 9 || a1 == 19) return (u64)-22;
        u64 *act = (u64 *)a2, *oact = (u64 *)a3;
        if (oact) {
            oact[0] = p->sig_handler[a1];
            oact[1] = p->sig_flags[a1];
            oact[2] = p->sig_restorer[a1];
            oact[3] = p->sig_blocked;
        }
        if (act) {
            u64 h = act[0], fl = act[1], rest = act[2];
            if (h && h != 1 && !(fl & 0x04000000UL)) return (u64)-22;
            p->sig_handler[a1] = h;          /* 0=DFL 1=IGN 其他=地址 */
            p->sig_flags[a1] = fl;
            p->sig_restorer[a1] = rest;
        }
        return 0;
    }
    case LNX_RT_SIGPROCMASK: {
        /* v1.30：sigprocmask(how, set, old, sigsetsize)。SIGKILL/
         * SIGSTOP 的位强行清掉（不可阻塞）。 */
        struct proc *p = (struct proc *)proc_cur();
        if (!p) return 0;
        u64 *set = (u64 *)a2, *old = (u64 *)a3;
        if (old) *old = p->sig_blocked;
        if (set) {
            u64 v = *set & ~((1UL << 8) | (1UL << 18));   /* 排除 KILL/STOP */
            if (a1 == 0) p->sig_blocked |= v;             /* SIG_BLOCK */
            else if (a1 == 1) p->sig_blocked &= ~v;       /* SIG_UNBLOCK */
            else if (a1 == 2) p->sig_blocked = v;         /* SIG_SETMASK */
            else return (u64)-22;
        }
        return 0;
    }
    case LNX_RT_SIGRETURN:
        /* v1.30：handler 返回后经 glibc restorer 走这里，从信号
         * 帧恢复全部现场（含阻塞掩码），返回值=被中断时的 rax */
        return (u64)proc_do_sigreturn(frame);
    case LNX_FUTEX:
        /* v1.69：futex 真排队——pthread_join 和争用互斥锁都靠它。
         * WAIT：值对不上（已被唤醒）按 Linux 语义回 -EAGAIN；对得上
         * 就在等待队列挂号、挂 BLOCKED 牌睡大觉（v1.69 起不再轮询），
         * 被 futex_wake_addr 点名（或值自己变了）才醒。WAKE：按地址
         * 查队列点名叫醒至多 n 个等待者。其余命令（REQUEUE 等）先当
         * 无事发生。 */
        {
            /* v1.67 修复：op 取低 7 位（0-63 是命令编号），PRIVATE(128)/
             * CLOCK_REALTIME(256) 是高位标志。原来写 ~127 把命令位全
             * 掩掉、标志位全留下——WAIT_BITSET|CLOCK_REALTIME(0x109)
             * 掩完还是 0x109，掉进「当 WAKE 办」白返回，glibc 拿到假
             * 成功在用户态无限空转（实测 linuxpt 卡死在 join）。 */
            int op = (int)(a2 & 0x7FUL);
            if (op == 0 || op == 9) {             /* WAIT / WAIT_BITSET */
                volatile u32 *w = (volatile u32 *)a1;
                u32 want = (u32)a3;
                /* v1.89.14 探针：EAGAIN 路径留痕——join 提前返回的头号
                 * 嫌疑就是这里（值对不上直接回，不留任何串口痕迹） */
                if (*w != want) {
                    serial_puts("[fe] t="); serial_putint(sched_cur_task());
                    serial_puts(" u="); serial_puthex64(a1);
                    serial_puts(" w="); serial_puthex64((unsigned long)want);
                    serial_puts(" g="); serial_puthex64((unsigned long)*w);
                    serial_puts("\n");
                    return (u64)-11;  /* -EAGAIN */
                }
                /* v1.91.9：WAIT 超时接 a4（44 案修复，12-22 晚场圆桌
                 * 批准）。语义坑：op=0 的 a4=相对时长，op=9 的 a4=
                 * 绝对时刻（无 CLOCK_REALTIME(256) 标志=MONOTONIC，
                 * 有=REALTIME 墙钟 rtc_wall_secs 换算）。a4=NULL=
                 * 无限等维持不变。统一换算 sys_ticks 截止（10ms/
                 * tick），时钟 tick 经 futex_q_tick 点名唤醒，醒后
                 * 自查截止回 -ETIMEDOUT；值变（EAGAIN）优先于超时。 */
                u32 fdl = 0;
                int ftimed = 0;
                if (a4) {
                    volatile u64 *ts = (volatile u64 *)a4;
                    u64 tsec = ts[0], tnsec = ts[1];
                    if (tnsec > 999999999UL) return (u64)-22;
                    u64 nt = tsec * 100
                           + (tnsec + 9999999UL) / 10000000UL;
                    ftimed = 1;
                    if (op == 0)                      /* 相对时长 */
                        fdl = (u32)((long)tsec < 0
                            ? (u64)sys_ticks : sys_ticks + nt);
                    else if (!(a2 & 256))             /* MONOTONIC 绝对 */
                        fdl = (u32)nt;
                    else {                            /* REALTIME 绝对 */
                        u64 now = rtc_wall_secs();
                        fdl = (u32)(tsec <= now ? (u64)sys_ticks
                            : sys_ticks + (tsec - now) * 100
                              + (tnsec + 9999999UL) / 10000000UL);
                    }
                }
                int my = sched_cur_task();
                /* v1.89.27 [fw] 全轨迹探针：每笔 WAIT 挂号留痕（含
                 * uaddr/want），停滞对账时与 [fk]/[wake] 逐笔对上。 */
                if (my >= 0) {
                    serial_puts("[fw] t="); serial_putint(my);
                    serial_puts(" u="); serial_puthex64(a1);
                    serial_puts(" w="); serial_puthex64((unsigned long)want);
                    serial_puts("\n");
                    futex_q_add(a1, my, fdl);   /* v1.91.9：挂号带截止 */
                }
                /* v1.89.92 [fdump] 44 悬案画像探针（v1.89.95 摘除）：
                 * r19003a 实测其十六进制倾倒触发 [fld] 洪流断路器
                 * （caller=serial_puthex64），t=29018 掐断全局串口，
                 * [pfR] 零命中未到风暴点。画像素材已收（44 等
                 * 0x153129f8，栈窗返回链 0x4029402/0x4000b78/
                 * 0x4007a10/0x40215cb），本班让路 [pfR] 通道。 */
                if (0 && want == 0xffffffffUL && a1 >= 0x15000000ULL
                    && a1 < 0x16000000ULL) {
                    volatile u32 *dp;
                    int row, k;
                    serial_puts("[fdump] t="); serial_putint(my);
                    serial_puts(" u="); serial_puthex64(a1); serial_puts("\n");
                    for (row = -8; row < 8; row++) {
                        dp = (volatile u32 *)(a1 + (long)row * 16);
                        serial_puthex64((unsigned long)dp); serial_puts(":");
                        for (k = 0; k < 4; k++) {
                            serial_puts(" ");
                            serial_puthex64((unsigned long)dp[k]);
                        }
                        serial_puts("\n");
                    }
                    serial_puts("[fdump] stk rsp=0000000003e58d68\n");
                    for (row = 0; row < 12; row++) {
                        dp = (volatile u32 *)(0x3e58d00ULL
                                              + (unsigned long)row * 16);
                        serial_puthex64((unsigned long)dp); serial_puts(":");
                        for (k = 0; k < 4; k++) {
                            serial_puts(" ");
                            serial_puthex64((unsigned long)dp[k]);
                        }
                        serial_puts("\n");
                    }
                }
                /* v1.89.26：窗口①二次复查——查值与挂号之间没上锁，
                 * -smp 2 下 waker 可能已写值+WAKE（那时队列还空，
                 * WAKE 扑空）。挂完号再查一次，值变了就销号走人：
                 * 语义上等于「睡下前唤醒已到」，按 Linux 口径回
                 * -EAGAIN 让 glibc 重走一遍。配合 sched 的
                 * pending_wake（窗口②），挂号到 block 之间任何
                 * 时刻落进的 WAKE 都不再丢。 */
                if (*w != want) {
                    if (my >= 0) futex_q_del(my);
                    serial_puts("[fwx] t="); serial_putint(my);
                    serial_puts(" u="); serial_puthex64(a1);
                    serial_puts(" w="); serial_puthex64((unsigned long)want);
                    serial_puts(" g="); serial_puthex64((unsigned long)*w);
                    serial_puts("\n");
                    return (u64)-11;  /* -EAGAIN */
                }
                /* v1.89.26：原 [futex] blk 详单打印撤除——与 sched_block
                 * 的 [blk] chan=futex 完全重复，还占内核体积、拖慢
                 * 挂号→block 窗口（慢速串口正是丢唤醒竞窗的土壤）。
                 * 竞态恢复路径见下方 wrace 留痕。 */
                for (;;) {
                    sched_block("futex");         /* v1.69：挂牌睡大觉 */
                    asm volatile("sti");
                    asm volatile("hlt");
                    struct proc *cp = (struct proc *)proc_cur();
                    if (cp && cp->pending_sig) {  /* 睡中被信号点名，回边界了断 */
                        if (my >= 0) futex_q_del(my);
                        return (u64)-4;           /* -EINTR */
                    }
                    if (*w != want) break;        /* 值变了（解锁/退场清 tid） */
                    /* v1.91.9：超时出口——futex_q_tick 点名（或自己
                     * 醒来）后到这里，截止已过就摘号回 -ETIMEDOUT。
                     * 值变检查在其上，EAGAIN 优先级高于超时。 */
                    if (ftimed && (long)(sys_ticks - (u64)fdl) >= 0) {
                        if (my >= 0) futex_q_del(my);
                        serial_puts("[ft] t="); serial_putint(my);
                        serial_puts("\n");
                        return (u64)-110;         /* -ETIMEDOUT */
                    }
                    /* 假醒——glibc 总是先写值后叫醒，正常到不了这；
                     * 万一到了就挂回去接着睡 */
                }
                if (my >= 0) futex_q_del(my);
                return 0;
            }
            if (op == 1 || op == 10) {            /* WAKE / WAKE_BITSET */
                /* v1.91.8 [fko] op 留痕（futex44 作战卡第 3 步，12-22
                 * 16:23 班执行）：[fk] 只有 uaddr/n/hit，op 立即数此前
                 * 无处可查——musl 71 处变量 op 定谳缺口。只加打印，
                 * 不改 WAKE 语义与编排逻辑。 */
                serial_puts("[fko] t="); serial_putint(sched_cur_task());
                serial_puts(" op="); serial_putint(op); serial_puts("\n");
                return (u64)futex_wake_addr(a1, (int)a3);
            }
            /* v1.91.8 [fu] 假成功留痕：REQUEUE(3/4)/WAKE_OP(5)/PI 族
             * (6/7/8/13)/FD(2)/WAITV(31) 此前静默 return 0，火狐实际
             * 用了哪些操作码无法对账（踩点笔记嫌疑换位定谳数据）。
             * 打一行即走，语义仍为假成功，不改编排逻辑。 */
            serial_puts("[fu] t="); serial_putint(sched_cur_task());
            serial_puts(" op="); serial_putint(op);
            serial_puts(" u="); serial_puthex64(a1); serial_puts("\n");
            return 0;                             /* REQUEUE 等：先当无事发生 */
        }
    case LNX_GETTID:
        /* v1.67：gettid——线程各回各的真 tid（getpid 仍回组长 pid） */
        return (u64)(proc_cur() ? ((struct proc *)proc_cur())->pid : 1);
    case LNX_IOCTL: {
        /* v1.31：termios——tcgetattr/tcsetattr 底层就是
           ioctl(0, TCGETS/TCSETS, &termios)。
           v1.76：按 fd 类型分流——/dev/fb0 答帧缓冲三问加 pan
           （links fb 驱动进门四件事，Linux fb 头文件口径）；
           控制台答 termios 加 VT_*（links fb 驱动要拿 VT 模式，
           我们只有一个屏永远「活跃」，全部装没事回 0）。 */
        if (vfs_fb_info((int)a1, 0, 0, 0, 0, 0) == 0) {
            u32 fw, fh, fp, fsz, fphys;
            vfs_fb_info((int)a1, &fphys, &fw, &fh, &fp, &fsz);
            if (a2 == 0x4600) {              /* FBIOGET_VSCREENINFO */
                struct { u32 xres, yres, xres_v, yres_v, xoff, yoff;
                         u32 bpp, gray;
                         u32 roff, rlen, rmsb, goff, glen, gmsb, boff, blen, bmsb, toff, tlen, tmsb;
                         u32 nonstd, activate, height, width, accel;
                         u32 rest[15]; } *v = (void *)a3;
                for (u32 k = 0; k < sizeof(*v)/4; k++) ((u32 *)v)[k] = 0;
                v->xres = fw; v->yres = fh;
                v->xres_v = fw; v->yres_v = fh;
                v->bpp = 32;
                v->roff = 16; v->rlen = 8;   /* 32bpp：字节序 BBGGRR */
                v->goff = 8;  v->glen = 8;
                v->boff = 0;  v->blen = 8;
                ((u32 *)v)[33] = 2;          /* vmode = FB_VMODE_NONINTERLACED */
                return 0;
            }
            if (a2 == 0x4601) return 0;      /* FBIOPUT_VSCREENINFO：收下装没事 */
            if (a2 == 0x4602) {              /* FBIOGET_FSCREENINFO */
                struct { u8 id[16]; u64 smem_start; u32 smem_len;
                         u32 type, type_aux, visual;
                         u16 xpanstep, ypanstep, ywrapstep;   /* 真实布局是 u16 */
                         u32 line_length; u64 mmio_start; u32 mmio_len, accel;
                         u16 caps, rsv[2]; } *fi = (void *)a3;
                for (u32 k = 0; k < sizeof(*fi)/4; k++) ((u32 *)fi)[k] = 0;
                fi->id[0]='X'; fi->id[1]='H'; fi->id[2]='G'; fi->id[3]='F'; fi->id[4]='B';
                fi->smem_start = fphys;
                fi->smem_len = fsz;
                fi->type = 0;                /* FB_TYPE_PACKED_PIXELS */
                fi->visual = 2;              /* FB_VISUAL_TRUECOLOR */
                fi->line_length = fp;
                return 0;
            }
            if (a2 == 0x4606) return 0;      /* FBIOPAN_DISPLAY：单屏无 pan */
            return (u64)-25;                 /* -ENOTTY：其余命令不认 */
        }
        if (vfs_console_fd((int)a1)) {
            if (a2 == 0x5401 || a2 == 0x5402)
                return (u64)termios_ioctl(a2, a3);
            /* VT_GETMODE/SETMODE/WAITACTIVE/ACTIVATE/RELDISP：单屏恒活跃 */
            if (a2 >= 0x5601 && a2 <= 0x5605) return 0;
        }
        return (u64)-25;                     /* -ENOTTY：不是终端设备 */
    }
    case LNX_ACCESS:
        /* v1.70：真检查——procfs/裸盘/MFS 里查得到就算存在。
           以前恒回 -2，busybox 开场 access 一把就以为啥都没有。 */
        return (u64)vfs_access((const char *)a1, (int)a2);
    case LNX_GETPID:
        /* v1.18：真 pid（原来是恒定 42）
         * v1.89.5：线程的 getpid 必须回组长 pid（真 Linux 语义：
         * getpid=进程 id，gettid=线程 id）。以前线程各回各 tid——
         * 火狐 mojo Endpoint::Bind 断言 mMyPid == GetCurrentProcId()
         * （process_util_posix.cc:52 直接 getpid()），Endpoint 在
         * 主线程建档、工作线程绑定，两边 getpid 不一致就必炸断言，
         * MOZ_CRASH 写空指针 → PAGE FAULT at 0 (err 7) 停机
         * （e26d/e26f 案发现场，getrandom 修复后仍复现的真根因）。 */
        {
            struct proc *p = (struct proc *)proc_cur();
            if (!p) return 42;
            return p->is_thread ? (u64)p->tgid : (u64)p->pid;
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
        /* v1.85 调试：GTK setuid 检查定位——打印四个身份调用号与返回值。
           v1.86：同时镜像到 COM1 串口（-serial file: 全量落盘，防滚屏丢行） */
        return (u64)user_current_uid();  /* v1.54：报 shell 真实身份，不再写死 */
    case LNX_GETGROUPS:
        return 0;                        /* v1.54：没有补充组，busybox id 安心 */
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
    case LNX_READV:
        /* v1.40：readv(fd, iov, iovcnt)——musl 的 fread 底下走它
           （stdio 缓冲 + 用户缓冲两段一起要），没有它 fopen 出来的
           文件一个字节都读不到，mbedTLS 读 /dev/urandom 就这么栽的。
           逐段调 vfs_read 拼总数，某段读不满就停（真 readv 同款）。
           socket 仍走 tcp_recv（只填第一段）。 */
        if (a1 >= 100 && a1 < 104) {
            if (sock_slot((int)a1) < 0) return (u64)-9;
            const u64 *iov0 = (const u64 *)a2;
            int r = tcp_recv((u8 *)iov0[0], (u32)iov0[1], 500);
            if (r > 0) return (u64)r;
            if (r == 0) return 0;
            return (u64)-11;
        }
        {
            u64 total = 0;
            for (u64 i = 0; i < a3; i++) {
                const u64 *iov = (const u64 *)a2 + i * 2;
                if (!iov[1]) continue;
                long r = vfs_read((int)a1, (void *)iov[0], (u32)iov[1]);
                if (r <= 0) break;
                total += (u64)r;
                if ((u32)r < iov[1]) break;
            }
            return total;
        }
    case LNX_UNAME: {
        /* uname(buf)：glibc 的 utsname 是 6 个 65 字节字段。
           v1.70 修 bug：buf 是第 1 参（a1），以前写成 a2——
           busybox uname -a 只打出 "Linux" 就是这么栽的。 */
        struct { char f[65]; } *u = (void *)a1;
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
        /* v1.40：真实墙钟。之前只回「开机以来」的秒数，进程眼里的
           现在是 1970-01-01，mbedTLS 验证书直接判 BADCERT_FUTURE。
           CLOCK_REALTIME(0)/gettimeofday 走 CMOS RTC 换算的纪元秒
           （QEMU 把 CMOS 设成主机 UTC），亚秒部分用 sys_ticks 凑；
           其他 clockid（MONOTONIC 等）保持开机以来的相对时间。 */
        u64 wall = rtc_wall_secs();
        u32 t = sys_ticks;
        u64 sec, sub;
        int realtime = (nr == LNX_GETTIMEOFDAY) || a1 == 0;
        if (realtime) { sec = wall; sub = t % 100; }
        else          { sec = t / 100; sub = t % 100; }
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
        /* getrandom(buf, len)：没有熵源，用 xorshift 凑合
           （栈金丝雀之类不靠它保命）。
           v1.89.4：种子改持久状态——以前每次调用都从
           0x1234ABCD^sys_ticks 重算，10ms 一拍，同一 tick 内
           两次 getrandom(8) 输出完全相同。火狐 mojo 的端口名
           = 两次 RandomUint64OrDie（getrandom），快速建端口对
           必然撞名 → ERROR_PORT_EXISTS → Endpoint::Bind 断言
           → PAGE FAULT（e26d 案发现场）。改成跨调用推进的
           全局状态，再混入地址 ASLR 位，永不重样。 */
        static u32 grng_state = 0;
        if (!grng_state) grng_state = 0x1234ABCDu ^ (u32)sys_ticks;
        u8 *p = (u8 *)a1;
        u32 s = grng_state;
        for (u64 k = 0; k < a2; k++) {
            s ^= s << 13; s ^= s >> 17; s ^= s << 5;
            p[k] = (u8)s;
        }
        grng_state = s ^ (u32)(a2 << 8) ^ (u32)sys_ticks;   /* 按调用推进 */
        return a2;
    }
    case LNX_RSEQ:
        return (u64)-38;                     /* -ENOSYS：glibc 会自己降级 */
    /* ---- v1.18：进程家族 ----
     * glibc 的 fork() 在 x86-64 上走 clone(56)，flags 只带
     * SIGCHLD + 子进程 tid 登记（无 CLONE_VM），照 fork 语义办。 */
    case LNX_FORK:
        return (u64)proc_do_fork(frame);
    case LNX_CLONE:
        /* v1.67：带 CLONE_VM = pthread_create 的线程路径（共享地址
         * 空间）；不带 = glibc fork 的老路。clone 第 5 参（tls）
         * 在用户 r8 = frame[7]，分发函数只带 4 个参数。 */
        {
            u64 cr = (u64)proc_do_clone(a1, a2, a3, a4, frame[7], frame);
            /* v1.89：clone 现场追踪——火狐 PR_CreateThread failed 定位
             * v1.89.2：补串口镜像（printf 只上屏不进 -serial 落盘）；
             * 每次 clone 都上串口，不筛 CLONE_VM，fork 类也留痕 */
            serial_puts("[cl] fl="); serial_puthex64(a1);
            serial_puts(" newsp="); serial_puthex64(a2);
            serial_puts(" ret="); serial_puthex64((unsigned long)(long)cr);
            serial_puts("\n");
            /* v1.89.32 决定性实验：fork 类上屏镜像一并摘除（printf 热路径清零） */
            return cr;
        }
    case LNX_WAIT4:
        /* wait4(pid, status, options, rusage)：阻塞等子进程 */
        return (u64)proc_do_wait(a1, a2);
    case LNX_KILL:
        return (u64)proc_do_kill(a1, a2);
    case LNX_TGKILL:
        /* v1.30：tgkill(tgid, tid, sig)——glibc 的 raise() 底下走它。
         * 单线程模型 tid==tgid==pid，按 kill 办。 */
        return (u64)proc_do_kill(a1, a3);
    case LNX_EXECVE:
        /* v1.29：先把用户态的 argv/envp 串抄进内核——
           proc_do_exec 会清零整个用户区，晚了就全是零页 */
        linux_exec_capture((const char **)a2, (const char **)a3);
        return (u64)proc_do_exec(a1, frame);
    /* ---- v1.19：文件描述符（open/read/write/lseek/fstat）----
     * glibc 的 fopen/fclose/fgets/fprintf 底下就是这几个调用。 */
    case LNX_OPEN:
        /* v1.89.10 诊断（e26q）：open 路径串口镜像——ld.so 装库走
           open+mmap，路径行与 [mm] mmap 行按时间对照即可把每个
           库的基址归属定案（00:23 班"补库基址串口镜像"提议落地）。 */
        {
            u64 ofd = vfs_open((const char *)a1, (int)a2);
            serial_puts("[open] path=\""); serial_puts((const char *)a1);
            serial_puts("\" ret="); serial_puthex64(ofd); serial_puts("\n");
            return ofd;
        }
    case LNX_OPENAT:
        /* openat(dirfd, path, flags, mode)：dirfd 只有 AT_FDCWD
           （或绝对路径）有意义，其余当 AT_FDCWD 办。 */
        {
            u64 ofd = vfs_open((const char *)a2, (int)a3);
            serial_puts("[open] path=\""); serial_puts((const char *)a2);
            serial_puts("\" ret="); serial_puthex64(ofd); serial_puts("\n");
            return ofd;
        }
    case LNX_CLOSE:
        /* v1.68：fd 120-139 是 eventfd/timerfd——close 清槽 */
        if (a1 >= EVT_BASE && a1 < EVT_BASE + EVT_N) {
            int i = a1 - EVT_BASE;
            if (!evtfd[i].inuse) return (u64)-9;
            evtfd[i].inuse = 0;
            return 0;
        }
        /* v1.68：fd 140-143 是 epoll 实例——close 释放实例 */
        if (a1 >= EPFD_BASE && a1 < EPFD_BASE + EPINST_N) {
            int i = a1 - EPFD_BASE;
            if (!epinst[i].inuse) return (u64)-9;
            epinst[i].inuse = 0;
            return 0;
        }
        /* v1.21：fd 100-103 是 socket——close = 发 FIN 挂电话 + 清槽
           （v1.78：UDP 槽没有 FIN，直接清账） */
        if (a1 >= 100 && a1 < 104) {
            int s = sock_slot((int)a1);
            if (s < 0) return (u64)-9;
            sock_open[s] = 0;
            sock_bind_port[s] = 0;
            if (sock_type[s] == 2) udp_sock[s].sport = 0;
            sock_type[s] = 0;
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
    case LNX_STAT:
        /* v1.36：stat(path, buf)——musl 直接用 4 号，等价于
           fstatat(AT_FDCWD, path, buf, 0) */
        return (u64)vfs_fstatat(AT_FDCWD, (const char *)a1, (void *)a2);
    /* ---- v1.21：网络四件套 ----
     * socket → connect → send/recv → close，glibc 程序上网的
     * 完整链路。内核 TCP 栈是单连接的，socket 表只管记账。 */
    case LNX_SOCKET: {
        /* socket(domain, type, protocol)：v1.78 放行 AF_INET 上的
           SOCK_STREAM 和 SOCK_DGRAM——musl 的 type 高位带
           SOCK_CLOEXEC/NONBLOCK 旗，只看低 8 位；UDP 只认协议
           0/17(IPPROTO_UDP)。 */
        if (a1 != 2) return (u64)-97;               /* -EAFNOSUPPORT */
        u64 st = a2 & 0xFF;
        if (st != 1 && st != 2) return (u64)-97;
        if (st == 2 && a3 != 0 && a3 != 17) return (u64)-97;
        for (int i = 0; i < 4; i++)
            if (!sock_open[i]) {
                sock_open[i] = 1;
                sock_type[i] = (u8)st;
                udp_sock[i].sport = 0;
                udp_sock[i].rd = udp_sock[i].wr = 0;
                udp_sock[i].connected = 0;
                return 100 + i;
            }
        return (u64)-24;                            /* -EMFILE：槽满了 */
    }
    case LNX_CONNECT: {
        /* connect(fd, sockaddr_in*, len)：地址结构里 sin_port 在
           偏移 2（大端两字节），sin_addr 在偏移 4（网络序）——
           tcp_connect 要的正是这种大端存法，照抄不解码。 */
        int s = sock_slot((int)a1);
        if (s < 0) return (u64)-9;
        const u8 *sa = (const u8 *)a2;
        u16 port = (u16)((sa[2] << 8) | sa[3]);
        u32 ip = ((u32)sa[4] << 24) | ((u32)sa[5] << 16) |
                 ((u32)sa[6] << 8)  | (u32)sa[7];
        if (sock_type[s] == 2) {
            /* v1.78：UDP connect 只记住对端，不发包（无连接） */
            udp_sock[s].connected = 1;
            udp_sock[s].dip = ip;
            udp_sock[s].dport = port;
            return 0;
        }
        return (u64)tcp_connect(ip, port);
    }
    case LNX_SENDTO: {
        /* sendto(fd, buf, len, flags, addr, addrlen)：TCP 走老路；
           v1.78 UDP 按目的地址发（没给地址就用 connect 记的对端），
           本地端口没定就领一个临时口（每槽一个，互不撞车）。 */
        int s = sock_slot((int)a1);
        if (s < 0) return (u64)-9;
        if (sock_type[s] == 1) {
            if (tcp_send((const u8 *)a2, (u32)a3) != 0) return (u64)-1;
            return a3;
        }
        u32 dip; u16 dprt;
        u64 a5 = frame[7];              /* 第 5 参：用户 r8（sockaddr*） */
        if (a5) {
            const u8 *sa = (const u8 *)a5;
            dprt = (u16)((sa[2] << 8) | sa[3]);
            dip = ((u32)sa[4] << 24) | ((u32)sa[5] << 16) |
                  ((u32)sa[6] << 8)  | (u32)sa[7];
        } else if (udp_sock[s].connected) {
            dip = udp_sock[s].dip; dprt = udp_sock[s].dport;
        } else {
            return (u64)-22;                        /* -EINVAL：没地方发 */
        }
        if (!udp_sock[s].sport) udp_sock[s].sport = (u16)(40000 + s);
        u8 ipb[4] = { (u8)(dip >> 24), (u8)(dip >> 16),
                      (u8)(dip >> 8),  (u8)dip };
        net_udp_send_to(ipb, udp_sock[s].sport, dprt,
                        (const u8 *)a2, (u32)a3);
        return a3;
    }
    case LNX_RECVFROM: {
        /* recvfrom(fd, buf, len, flags, addr, addrlen)：TCP 走老路；
           v1.78 UDP 从收包环取一包，超时回 -EAGAIN(-11)。
           addr 给了就抄回源地址（musl resolv 核对回包来源用）。 */
        int s = sock_slot((int)a1);
        if (s < 0) return (u64)-9;
        if (sock_type[s] == 1) {
            int r = tcp_recv((u8 *)a2, (u32)a3, 500);
            if (r > 0) return (u64)r;
            if (r == 0) return 0;                   /* 对方关连接 = EOF */
            return (u64)-11;
        }
        {
            u64 a5 = frame[7], a6 = frame[6]; /* 第5/6参：r8/r9 */
            return (u64)udp_sock_recv_core(s, (u8 *)a2, (u32)a3, a5, a6);
        }
    }
    /* ---- v1.68：服务端 socket ----
     * 单连接 TCP 栈上的最小服务端：bind 记端口、listen 开门、
     * accept 接客。同一时刻只支持一个监听、一路连接（文档口径）。
     * accept 成功后连接就挂在同一个 fd 上（单连接栈没有独立的新
     * fd）——程序拿返回的 fd 直接 recv/send，close 挂断后栈自动
     * 回 LISTEN 接下一位。 */
    case LNX_BIND: {
        /* bind(fd, sockaddr_in*, len)：sin_port 在偏移 2（大端），
           原样记下；sin_addr 忽略（INADDR_ANY 语义，就守本机）。
           v1.78：UDP 把端口（主机序）记进收包环槽——回包按它分号。 */
        int s = sock_slot((int)a1);
        if (s < 0) return (u64)-9;
        const u8 *sa = (const u8 *)a2;
        sock_bind_port[s] = (u16)((sa[2] << 8) | sa[3]);
        if (sock_type[s] == 2) udp_sock[s].sport = sock_bind_port[s];
        return 0;
    }
    case LNX_LISTEN: {
        /* listen(fd, backlog)：backlog 装没事，单连接排不上队 */
        int s = sock_slot((int)a1);
        if (s < 0) return (u64)-9;
        return (u64)tcp_listen(sock_bind_port[s]);
    }
    case LNX_ACCEPT:
    case LNX_ACCEPT4: {
        /* accept(fd, addr*, addrlen*)：等门口的客人握手完。
           最多等 5 秒，超时回 -EAGAIN 让程序重试（配合 poll 正好）。
           成功把对方地址抄进 sockaddr_in（可选），返回同一个 fd。 */
        int s = sock_slot((int)a1);
        if (s < 0) return (u64)-9;
        u64 start = sys_ticks;
        for (;;) {
            if (tcp_accept(50) == 0) break;      /* 客人进来了 */
            if (sys_ticks - start >= 500) return (u64)-11;   /* -EAGAIN */
        }
        if (a2) {
            u8 *out = (u8 *)a2;
            u32 pip = tcp_peer_ip();
            u16 pport = tcp_peer_port();
            out[0] = 2; out[1] = 0;              /* AF_INET=2（小端） */
            out[2] = (u8)(pport >> 8); out[3] = (u8)pport;
            out[4] = (u8)(pip >> 24); out[5] = (u8)(pip >> 16);
            out[6] = (u8)(pip >> 8);  out[7] = (u8)pip;
            if (a3 && *(u32 *)a3 >= 16) *(u32 *)a3 = 16;
        }
        return a1;
    }
    case LNX_GETSOCKNAME: {
        /* getsockname(fd, addr*, addrlen*)：报自己绑的端口和网卡 IP */
        int s = sock_slot((int)a1);
        if (s < 0) return (u64)-9;
        if (a2) {
            u8 *out = (u8 *)a2;
            u32 mip = net_my_ip();
            u16 port = sock_bind_port[s];
            out[0] = 2; out[1] = 0;
            out[2] = (u8)(port >> 8); out[3] = (u8)port;
            out[4] = (u8)(mip >> 24); out[5] = (u8)(mip >> 16);
            out[6] = (u8)(mip >> 8);  out[7] = (u8)mip;
            if (a3 && *(u32 *)a3 >= 16) *(u32 *)a3 = 16;
        }
        return 0;
    }
    case LNX_GETPEERNAME: {
        /* getpeername(fd, addr*, addrlen*)：报对方的地址 */
        int s = sock_slot((int)a1);
        if (s < 0) return (u64)-9;
        if (a2) {
            u8 *out = (u8 *)a2;
            u32 pip = tcp_peer_ip();
            u16 pport = tcp_peer_port();
            out[0] = 2; out[1] = 0;
            out[2] = (u8)(pport >> 8); out[3] = (u8)pport;
            out[4] = (u8)(pip >> 24); out[5] = (u8)(pip >> 16);
            out[6] = (u8)(pip >> 8);  out[7] = (u8)pip;
            if (a3 && *(u32 *)a3 >= 16) *(u32 *)a3 = 16;
        }
        return 0;
    }
    case LNX_SETSOCKOPT:
        /* setsockopt(...)：SO_REUSEADDR/TCP_NODELAY 之类全装没事 */
        return 0;
    case LNX_GETSOCKOPT: {
        /* getsockopt(fd, lvl, opt, val*, len*)：第 5 参 optlen 指针
           在用户 r8（frame[7]）。SO_ERROR(4) 要真答 0，其余也填 0
           ——都答「没问题」。 */
        if (a4) {
            *(u32 *)a4 = 0;
            u64 *lenp = (u64 *)frame[7];
            if (lenp) *(u32 *)lenp = 4;
        }
        return 0;
    }
    /* ---- v1.68：poll / select 家族 ----
     * 三家共用 fd_ready 就绪判断。poll 的 struct pollfd 是 8 字节
     * {int fd; short events; short revents;}，POLLIN=1、POLLOUT=4、
     * POLLNVAL=32；本层只报 POLLIN（读就绪），写就绪不判断。
     * select 的 fd_set 是 1024 位位图（128 字节），读集合里谁就绪
     * 就把谁的位留下、其余清掉，返回就绪个数。 */
    case LNX_POLL: {
        struct { int fd; short events, revents; } *pf = (void *)a1;
        int nfds = (int)a2, timeout = (int)a3;
        if (!pf || nfds <= 0) return (u64)-22;
        u64 start = sys_ticks;
        u64 want = (timeout > 0) ? (u64)((timeout + 9) / 10) : 0;   /* ms → tick */
        for (;;) {
            net_poll();
            int n = 0;
            for (int i = 0; i < nfds; i++) {
                pf[i].revents = 0;
                if (pf[i].fd < 0) continue;      /* Linux 语义：fd<0 整项忽略 */
                if ((pf[i].events & 0x1) && fd_ready(pf[i].fd)) { pf[i].revents |= 0x1; n++; }   /* POLLIN */
                if ((pf[i].events & 0x4) && fd_ready_write(pf[i].fd)) { pf[i].revents |= 0x4; n++; }   /* POLLOUT：v1.77 */
            }
            if (n) return (u64)n;
            if (timeout == 0) return 0;          /* 只看一眼：没有就没有 */
            if (timeout > 0 && sys_ticks - start >= want) return 0;
            asm volatile("sti");
            asm volatile("hlt");                 /* 等下个 tick 再看 */
        }
    }
    case LNX_SELECT:
    case LNX_PSELECT6: {
        /* select(nfds, r, w, e, timeval*) / pselect6(..., timespec*, sigmask*)
           pselect6 的掩码参数忽略，超时从微秒换纳秒。
           v1.68 修虫：超时指针是第 5 参（用户 r8 = frame[7]），
           原来误读第 4 参 exceptfds——exceptfds 传 NULL 就被当成
           「无限死等」，glibc 的 select 底下走 pselect6，直接卡死。 */
        int nfds = (int)a1;
        u8 *rs = (u8 *)a2, *ws = (u8 *)a3;
        if (nfds > 1024) nfds = 1024;
        u64 start = sys_ticks, want = 0;
        u64 *tsp = (u64 *)frame[7];          /* 第 5 参：超时指针 */
        int infinite = (tsp == 0);
        if (!infinite) {
            u64 sec = tsp[0];
            u64 sub = tsp[1];
            u64 sub_tick = (nr == LNX_SELECT)
                ? (sub + 9999) / 10000                       /* 微秒 → tick */
                : (sub + 9999999) / 10000000;                /* 纳秒 → tick */
            want = sec * 100 + sub_tick;
        }
        for (;;) {
            net_poll();
            u8 outr[128], outw[128];
            for (int k = 0; k < 128; k++) { outr[k] = 0; outw[k] = 0; }
            int n = 0;
            for (int fd = 0; fd < nfds; fd++) {
                if (rs && (rs[fd >> 3] & (u8)(1 << (fd & 7)))) {
                    if (fd_ready(fd)) { outr[fd >> 3] |= (u8)(1 << (fd & 7)); n++; }
                }
                if (ws && (ws[fd >> 3] & (u8)(1 << (fd & 7)))) {
                    if (fd_ready_write(fd)) { outw[fd >> 3] |= (u8)(1 << (fd & 7)); n++; }   /* v1.77：写集合真判断 */
                }
            }
            if (n) {
                if (rs) for (int k = 0; k < 128; k++) rs[k] = outr[k];
                if (ws) for (int k = 0; k < 128; k++) ws[k] = outw[k];
                return (u64)n;
            }
            if (!infinite && sys_ticks - start >= want) {
                if (rs) for (int k = 0; k < 128; k++) rs[k] = 0;
                if (ws) for (int k = 0; k < 128; k++) ws[k] = 0;
                return 0;                            /* 超时：一个都没有 */
            }
            asm volatile("sti");
            asm volatile("hlt");
        }
    }
    case LNX_PPOLL: {
        /* ppoll(fds, nfds, timespec*, sigmask)：poll 的 timespec 版，
           掩码忽略；timeout=NULL 死等，{0,0} 看一眼就走。 */
        int nfds = (int)a2;
        u64 start = sys_ticks, want = 0;
        int infinite = (a3 == 0);
        if (!infinite) {
            u64 sec = *(u64 *)a3;
            u64 nsec = *(u64 *)(a3 + 8);
            want = sec * 100 + (nsec + 9999999) / 10000000;
        }
        for (;;) {
            net_poll();
            int n = 0;
            struct { int fd; short events, revents; } *pf = (void *)a1;
            for (int i = 0; i < nfds; i++) {
                pf[i].revents = 0;
                if (pf[i].fd < 0) continue;
                if ((pf[i].events & 0x1) && fd_ready(pf[i].fd)) { pf[i].revents |= 0x1; n++; }   /* POLLIN */
                if ((pf[i].events & 0x4) && fd_ready_write(pf[i].fd)) { pf[i].revents |= 0x4; n++; }   /* POLLOUT：v1.77 */
            }
            if (n) return (u64)n;
            if (!infinite && sys_ticks - start >= want) return 0;
            asm volatile("sti");
            asm volatile("hlt");
        }
    }
    /* ---- v1.68：eventfd / timerfd ----
     * 线程间通知（eventfd）和定时唤醒（timerfd）的最小实现，
     * 读写语义见文件开头 evtfd 表的注释。 */
    case LNX_EVENTFD:
    case LNX_EVENTFD2: {
        /* eventfd(initval, flags) / eventfd2(initval, flags)：
           领一个计数器 fd（120 起），初值 = initval。flags 装没事
           ——非阻塞语义天然成立：read 没货就回 -EAGAIN。 */
        for (int i = 0; i < EVT_N; i++)
            if (!evtfd[i].inuse) {
                evtfd[i].inuse = 1;
                evtfd[i].is_timer = 0;
                evtfd[i].count = a1;
                return EVT_BASE + i;
            }
        return (u64)-24;                     /* -EMFILE：槽满了 */
    }
    case LNX_TIMERFD_CREATE: {
        /* timerfd_create(clockid, flags)：领一个闹钟 fd，
           时钟 ID 不挑（都按 sys_ticks 的相对时间办）。 */
        for (int i = 0; i < EVT_N; i++)
            if (!evtfd[i].inuse) {
                evtfd[i].inuse = 1;
                evtfd[i].is_timer = 1;
                evtfd[i].armed = 0;
                evtfd[i].pending = 0;
                evtfd[i].period = 0;
                return EVT_BASE + i;
            }
        return (u64)-24;
    }
    case LNX_TIMERFD_SETTIME: {
        /* timerfd_settime(fd, flags, new_value, old_value)：
           new_value 是 struct itimerspec {it_interval; it_value}
           （两组 timespec，各 {秒, 纳秒}）。it_value 全零 = 撤闹钟；
           否则定绝对到期 tick。绝对时间(flags=1)不认，按相对办。 */
        if (a1 < EVT_BASE || a1 >= EVT_BASE + EVT_N) return (u64)-9;
        int i = a1 - EVT_BASE;
        if (!evtfd[i].inuse || !evtfd[i].is_timer) return (u64)-9;
        if (!a3) return (u64)-14;
        u64 isec = *(u64 *)a3, insec = *(u64 *)(a3 + 8);
        u64 vsec = *(u64 *)(a3 + 16), vnsec = *(u64 *)(a3 + 24);
        if (a4) {                            /* old_value：抄剩余时间 */
            evtfd_catchup(i);
            u64 rem = (evtfd[i].armed && (long)(evtfd[i].expire - sys_ticks) > 0)
                    ? evtfd[i].expire - sys_ticks : 0;
            *(u64 *)a4       = evtfd[i].period / 100;          /* it_interval 秒 */
            *(u64 *)(a4 + 8) = (evtfd[i].period % 100) * 10000000UL;
            *(u64 *)(a4 + 16) = rem / 100;                     /* it_value 秒 */
            *(u64 *)(a4 + 24) = (rem % 100) * 10000000UL;
        }
        u64 vticks = vsec * 100 + (vnsec + 9999999) / 10000000;
        u64 pticks = isec * 100 + (insec + 9999999) / 10000000;
        if (vticks == 0) {                   /* 撤闹钟 */
            evtfd[i].armed = 0;
            evtfd[i].period = 0;
            return 0;
        }
        evtfd[i].expire = sys_ticks + vticks;
        evtfd[i].period = pticks;   /* 0=一次性：catchup 响一次就撤，不会空转 */
        evtfd[i].armed = 1;
        evtfd[i].pending = 0;
        return 0;
    }
    case LNX_TIMERFD_GETTIME: {
        /* timerfd_gettime(fd, curr)：报周期和剩余时间 */
        if (a1 < EVT_BASE || a1 >= EVT_BASE + EVT_N) return (u64)-9;
        int i = a1 - EVT_BASE;
        if (!evtfd[i].inuse || !evtfd[i].is_timer) return (u64)-9;
        if (!a2) return (u64)-14;
        evtfd_catchup(i);
        u64 rem = (evtfd[i].armed && (long)(evtfd[i].expire - sys_ticks) > 0)
                ? evtfd[i].expire - sys_ticks : 0;
        *(u64 *)a2       = evtfd[i].period / 100;
        *(u64 *)(a2 + 8) = (evtfd[i].period % 100) * 10000000UL;
        *(u64 *)(a2 + 16) = rem / 100;
        *(u64 *)(a2 + 24) = (rem % 100) * 10000000UL;
        return 0;
    }
    /* ---- v1.22：管道、睡眠与小零件 ---- */
    case LNX_PIPE:
    case LNX_PIPE2: {
        /* pipe(fildes[2])：fildes[0]=读端 fildes[1]=写端。
           glibc 的 pipe() 底下走 pipe2(fds, 0)，flags=0 时两者一样。 */
        long pr = vfs_pipe((int *)a1);
        serial_puts("[pipe] r="); serial_putint((int)pr); serial_puts("\n");
        return (u64)pr;
    }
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
    case LNX_GETCWD: {
        /* getcwd(buf, size)：v1.70 起报进程自己的 cwd（chdir 可切） */
        struct proc *p = (struct proc *)proc_cur();
        const char *cwd = proc_cwd_get(p);
        u64 len = 0;
        while (cwd[len]) len++;
        len++;                               /* 连 NUL 一起算 */
        if (!a1) return (u64)-14;
        if (a2 < len) return (u64)-34;       /* -ERANGE */
        for (u64 i = 0; i < len; i++) ((u8 *)a1)[i] = cwd[i];
        return len;
    }
    case LNX_FCNTL:
        serial_puts("[fc] c="); serial_putint((int)a2); serial_puts("\n");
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
    /* ---- v1.67：epoll 三件套 ----
     * 就绪通知：程序把一批 fd 挂到 epoll 实例上，epoll_wait 一次
     * 问「这堆里谁有货」。就绪判断：socket 走 tcp_ready()（收缓冲
     * 有数据或对方已挂），管道读端走 vfs_pipe_ready()（有数据或
     * 已见 EOF），其余 fd 恒就绪。timeout：0=只看一眼就走，
     * >0=最多等这么多毫秒（100 tick = 1 秒，1 tick = 10ms），
     * -1=死等。每轮先泵 net_poll() 让网卡收包。 */
    case LNX_EPOLL_CREATE1:
        /* epoll_create1(flags)：flags 装没事，找个空实例 */
        for (int i = 0; i < EPINST_N; i++)
            if (!epinst[i].inuse) {
                epinst[i].inuse = 1;
                for (int j = 0; j < EPEV_N; j++) epinst[i].ev[j].inuse = 0;
                return EPFD_BASE + i;
            }
        return (u64)-24;                     /* -EMFILE：实例满了 */
    case LNX_EPOLL_CTL: {
        /* epoll_ctl(epfd, op, fd, event)：ADD(1)/MOD(2)/DEL(3)。
           event 指针是第 4 参（a4）。glibc 的 struct epoll_event 是
           packed：events(u32) 在 +0、data(u64) 在 +4，每项 12 字节。 */
        if (!epfd_ok(a1)) return (u64)-9;    /* -EBADF */
        struct epinst *inst = &epinst[a1 - EPFD_BASE];
        int op = (int)a2;
        int fd = (int)a3;
        if (op == 1) {                       /* EPOLL_CTL_ADD */
            for (int j = 0; j < EPEV_N; j++)
                if (!inst->ev[j].inuse) {
                    inst->ev[j].inuse = 1;
                    inst->ev[j].fd = fd;
                    inst->ev[j].events = a4 ? *(u32 *)a4 : 0;
                    inst->ev[j].data = a4 ? *(u64 *)(a4 + 4) : 0;
                    return 0;
                }
            return (u64)-12;                 /* -ENOMEM：项满了 */
        }
        if (op == 2) {                       /* EPOLL_CTL_MOD */
            for (int j = 0; j < EPEV_N; j++)
                if (inst->ev[j].inuse && inst->ev[j].fd == fd) {
                    inst->ev[j].events = a4 ? *(u32 *)a4 : 0;
                    inst->ev[j].data = a4 ? *(u64 *)(a4 + 4) : 0;
                    return 0;
                }
            return (u64)-2;                  /* -ENOENT：没挂过这个 fd */
        }
        if (op == 3) {                       /* EPOLL_CTL_DEL */
            for (int j = 0; j < EPEV_N; j++)
                if (inst->ev[j].inuse && inst->ev[j].fd == fd) {
                    inst->ev[j].inuse = 0;
                    return 0;
                }
            return (u64)-2;
        }
        return (u64)-22;                     /* -EINVAL */
    }
    case LNX_EPOLL_WAIT:
    case LNX_EPOLL_PWAIT: {
        /* epoll_wait(epfd, events, maxevents, timeout)
           epoll_pwait(epfd, events, maxevents, timeout, sigmask)
           pwait 的掩码参数忽略，照 wait 办。就绪就按注册顺序
           填 events 数组（events 原样回注册掩码，data 原样回
           注册值），返回就绪个数。 */
        if (!epfd_ok(a1)) return (u64)-9;
        struct epinst *inst = &epinst[a1 - EPFD_BASE];
        u8 *evout = (u8 *)a2;
        int maxev = (int)a3;
        int timeout = (int)a4;
        if (!evout || maxev <= 0) return (u64)-22;
        u64 start = sys_ticks;
        u64 want = (timeout > 0) ? (u64)((timeout + 9) / 10) : 0;   /* ms → tick */
        for (;;) {
            net_poll();
            int n = 0;
            for (int j = 0; j < EPEV_N && n < maxev; j++) {
                if (!inst->ev[j].inuse) continue;
                int fd = inst->ev[j].fd;
                int ready = fd_ready(fd);    /* v1.68：三家共用统一判断 */
                if (!ready) continue;
                *(u32 *)(evout + n * 12) = inst->ev[j].events;
                *(u64 *)(evout + n * 12 + 4) = inst->ev[j].data;
                n++;
            }
            if (n) return (u64)n;
            if (timeout == 0) return 0;      /* 只看一眼：没有就没有 */
            if (timeout > 0 && sys_ticks - start >= want) return 0;
            asm volatile("sti");
            asm volatile("hlt");             /* 等下个 tick 再看 */
        }
    }
    /* ---- v1.40：XHGOS 专属 DNS 后门（500 号）----
     * musl 静态程序不跑 glibc 的 nsswitch，域名解析没有常规路径
     * 可走。给自带 BIO 的程序（tls_test 等）开个直通口：
     * xhg_resolve(name) → net_dns()，成功返回主机序 u32 IP
     * （a.b.c.d = a<<24|b<<16|c<<8|d，和 connect 用的格式一致），
     * 失败返回负数。 */
    case 500: {
        if (net_dns((const char *)a1) != 0) return (u64)-1;
        return (u64)net_dns_ip();
    }
    /* ---- v1.43：XHGOS 专属 TLS 后门（501 号）----
     * 用户态程序把整个 HTTP 请求打包进 struct xhg_https 交给内核：
     * 内核做 DNS + TLS 1.3 握手 + 加密收发，把 HTTP 状态码、响应
     * 长度和响应原文写回来。AI 命令靠它甩掉 mbedTLS（瘦身 + 全栈
     * 自研闭环）。错误码映射：内核 TLS13_E_* 减 100（-101 TCP、
     * -102 解析、-107 DNS……），保证恒为负、不与 HTTP 状态码混淆。
     * struct xhg_https 布局（u64 槽位）：
     *   +0 host 指针, +8 port, +16 req 指针, +24 req_len,
     *   +32 resp 指针, +40 resp_max, +44 resp_len 出参, +48 status 出参 */
    case 501: {
        const u64 *st = (const u64 *)a1;
        const char *host = (const char *)st[0];
        u16 tport = (u16)st[1];
        const char *treq = (const char *)st[2];
        u32 treqlen = (u32)st[3];
        u8 *tresp = (u8 *)st[4];
        u32 trespmax = (u32)st[5];
        if (!host || !treq || !tresp || !trespmax) return (u64)-14;
        u32 trlen = 0;
        int tstatus = 0;
        int trc = tls13_http(host, tport, treq, treqlen,
                             tresp, trespmax, &trlen, &tstatus);
        if (trc != 0) return (u64)(trc - 100);
        u32 *out32 = (u32 *)&st[5];
        out32[1] = trlen;                    /* resp_len（+44） */
        *(u32 *)&st[6] = (u32)tstatus;       /* status（+48） */
        return 0;
    }
    /* ---- v1.70：兼容层四档冲刺——小调用全家桶 ---- */
    case LNX_LSTAT:
        /* lstat(path, buf)：busybox ls 靠它点文件类型（strace 实锤
           一次 ls 调 6 发）。/proc/self/fd/N 这类链接按普通文件报，
           busybox 不挑这个刺。 */
        return (u64)vfs_fstatat(AT_FDCWD, (const char *)a1, (void *)a2);
    case LNX_PWRITE64:
        /* pwrite64(fd, buf, n, off)：定偏移写，不挪 fd 指针 */
        return (u64)vfs_pwrite((int)a1, (const void *)a2, (u32)a3, a4);
    case LNX_SENDFILE: {
        /* sendfile(out_fd, in_fd, offset*, count)：busybox 的 cat/cp
           快车道（strace 实锤 cat 一发 40 号）。out 允许 1/2 控制台
           或 MFS fd；in 走 vfs_pread/vfs_read。offset 非 NULL 用它
           当读偏移（不动 in 的指针），否则顺着 in 往后读。 */
        static u8 sfbounce[4096];
        u64 done = 0;
        while (done < a4) {
            u32 chunk = (a4 - done) > 4096 ? 4096 : (u32)(a4 - done);
            long r;
            if (a3) r = vfs_pread((int)a2, sfbounce, chunk, *(u64 *)a3 + done);
            else    r = vfs_read((int)a2, sfbounce, chunk);
            if (r <= 0) break;
            long w = vfs_write((int)a1, sfbounce, (u32)r);
            if (w <= 0) break;
            done += (u64)w;
            if ((u32)r < chunk) break;
        }
        if (a3) *(u64 *)a3 += done;
        return (u64)done;
    }
    case LNX_CHDIR:
        /* chdir(path)：vfs_chdir 拼绝对路径、验目录、落账 */
        return (u64)vfs_chdir((const char *)a1);
    case LNX_READLINK:
    case LNX_READLINKAT: {
        /* readlink(path, buf, sz)：两类链接——
           1) /proc/self/fd/N 和 /proc/<pid>/fd/N：报十进制 fd 号
              （真 Linux 同款，busybox ls -l 靠它标链接）；
           2) v1.82 /proc/self/exe 和 /proc/<pid>/exe：报进程 exe 绝对
              路径——firefox-bin 的 GetBinaryPath 靠它定位应用目录，
              argv[0] 骗不过它。readlinkat 的 dirfd 忽略。 */
        const char *rp = (nr == LNX_READLINK) ? (const char *)a1 : (const char *)a2;
        char *rb = (nr == LNX_READLINK) ? (char *)a2 : (char *)a3;
        u64 rsz = (nr == LNX_READLINK) ? a3 : a4;
        int node = procfs_node(rp);
        if (node < 128) return (u64)-22;         /* v1.83：pid 节点从 128 起 */
        int kind = node % 128;
        char tmp[72];
        int n = 0;
        if (kind == 16) {                        /* exe：抄档案里的绝对路径 */
            struct proc *p = (struct proc *)proc_by_pid(node / 128);
            if (!p || !p->exe_path[0]) return (u64)-22;
            printf("[ex] readlink %s -> %s\n", rp, p->exe_path);  /* v1.83：验证火狐真来问 */
            while (p->exe_path[n] && n < (int)sizeof(tmp) - 1) {
                tmp[n] = p->exe_path[n];
                n++;
            }
        } else if (kind >= 32) {                  /* fd/N：十进制 fd 号（v1.83：kind 32 起） */
            int fd = kind - 32;
            if (fd == 0) tmp[n++] = '0';
            else {
                char d[8]; int m = 0;
                while (fd) { d[m++] = (char)('0' + fd % 10); fd /= 10; }
                while (m) tmp[n++] = d[--m];
            }
        } else {
            return (u64)-22;                     /* 其他节点没有链接语义 */
        }
        if ((u64)n > rsz) n = (int)rsz;      /* readlink 截断不报错 */
        for (int i = 0; i < n; i++) rb[i] = tmp[i];
        return (u64)n;
    }
    case LNX_SYMLINK:
        /* symlink(target, linkpath)：MFS 没有符号链接，明说 ENOSYS */
        return (u64)-38;
    case LNX_CHMOD:
    case LNX_FCHMODAT: {
        /* chmod(path, mode)：MFS 没有权限位，存在性校验后装成功 */
        const char *cp = (nr == LNX_CHMOD) ? (const char *)a1 : (const char *)a2;
        return (u64)vfs_access(cp, 0);       /* 在就 0，不在 -2 */
    }
    case LNX_FCHMOD:
        return 0;                            /* fd 是打开过的，装没事 */
    case LNX_GETRUSAGE: {
        /* getrusage(who, usage)：账本清零（教学内核没有 CPU 计量），
           bash/glibc 拿到全零不再挑刺。x86-64 的 rusage 共 144 字节。 */
        u8 *r = (u8 *)a2;
        for (int i = 0; i < 144; i++) r[i] = 0;
        return 0;
    }
    case LNX_SYSINFO: {
        /* sysinfo(info)：busybox free/ps 开场问内存。布局（x86-64）：
           +0 uptime | +32 totalram | +40 freeram | +80 procs(u16)
           | +104 mem_unit(u32)，共 112 字节。mem_stats 单位 KB。 */
        u8 *si = (u8 *)a1;                   /* v1.70 修 bug：info 是第 1 参（a1），以前写成 a2——同 uname 那个坑 */
        for (int i = 0; i < 112; i++) si[i] = 0;
        u32 total = 0, used = 0, free_ = 0;
        mem_stats(&total, &used, &free_);
        *(u64 *)(si + 0) = (u64)(sys_ticks / 100);
        *(u64 *)(si + 32) = (u64)total * 1024;
        *(u64 *)(si + 40) = (u64)free_ * 1024;
        *(u16 *)(si + 80) = 1;
        *(u32 *)(si + 104) = 1;              /* mem_unit = 1 字节 */
        return 0;
    }
    case LNX_SIGALTSTACK:
        return 0;                            /* 装没事：信号栈帧我们不管 */
    case LNX_EPOLL_CREATE:
        /* epoll_create(size)：size 参数 Linux 早就忽略，同 create1 */
        for (int i = 0; i < EPINST_N; i++)
            if (!epinst[i].inuse) {
                epinst[i].inuse = 1;
                for (int j = 0; j < EPEV_N; j++) epinst[i].ev[j].inuse = 0;
                return EPFD_BASE + i;
            }
        return (u64)-24;
    case LNX_FACCESSAT:
        /* faccessat(dirfd, path, mode, flags)：dirfd/flags 忽略 */
        return (u64)vfs_access((const char *)a2, (int)a3);
    case LNX_DUP3:
        /* dup3(oldfd, newfd, flags)：flags 装没事，其余同 dup2 */
        return (u64)vfs_dup2((int)a1, (int)a2);
    case LNX_MREMAP: {
        /* mremap(old, old_sz, new_sz, flags)：缩或不变回原址；扩容 =
           mmap 新区 + 搬旧内容（MREMAP_MAYMOVE 本来就允许搬家）。 */
        if (a3 <= a2) return a1;
        u64 nm = do_mmap(0, a3);
        if ((long)nm < 0) return nm;
        u8 *d = (u8 *)nm;
        u8 *s = (u8 *)a1;
        for (u64 i = 0; i < a2; i++) d[i] = s[i];
        return nm;
    }
    /* ---- v1.73：对齐真 Linux x86-64 调用表（373 号全覆盖）----
     * 真功能 / 装成功 / -EPERM 三档；没列的号走 default 回 -ENOSYS，
     * 与真 Linux 对未实现号的口径一致。 */
    case LNX_SCHED_YIELD:
    case LNX_MSYNC:
    case LNX_SHUTDOWN:
        return 0;                            /* 单核/内存盘/单连接：装没事 */
    case LNX_MINCORE: {
        /* mincore(addr, len, vec)：全报驻留（vec 每页 1 字节填 1） */
        u8 *v = (u8 *)a3;
        u64 pages = (a2 + 4095) / 4096;
        for (u64 i = 0; i < pages; i++) v[i] = 1;
        return 0;
    }
    case LNX_CREAT:
        /* creat(path, mode) = open(path, O_WRONLY|O_CREAT|O_TRUNC) */
        return (u64)vfs_open((const char *)a1, 0x241);
    case LNX_FTRUNCATE:
        /* v1.75：memfd 定长走真实现（池里划地盘），其余文件
         * 维持装成功（内存盘没有按位截断）。 */
        if (vfs_is_memfd((int)a1))
            return (u64)vfs_memfd_ftruncate((int)a1, a2);
        return 0;
    case LNX_FSYNC:
    case LNX_FDATASYNC:
    case LNX_FLOCK:
    case LNX_FCHDIR:
    case LNX_TRUNCATE:
    case LNX_FALLOCATE:
    case LNX_UTIME:
    case LNX_UTIMES:
    case LNX_FUTIMESAT:
    case LNX_UTIMENSAT:
    case LNX_FCHOWN:
    case LNX_SETRLIMIT:
    case LNX_SETITIMER:
    case LNX_ALARM:
    case LNX_SETPRIORITY:
    case LNX_SCHED_SETAFFINITY:
    case LNX_SCHED_SETPARAM:
    case LNX_SCHED_SETSCHEDULER:
    case LNX_CAPSET:
    case LNX_SETUID:
    case LNX_SETGID:
    case LNX_SETREUID:
    case LNX_SETREGID:
    case LNX_SETRESUID:
    case LNX_SETRESGID:
    case LNX_SETFSUID:
    case LNX_SETFSGID:
    case LNX_SETGROUPS:
    case LNX_SETPGID:
    case LNX_RT_SIGQUEUEINFO:
    case LNX_RT_TGSIGQUEUEINFO:
    case LNX_CLOSE_RANGE:
    case LNX_PERSONALITY:
        return 0;                            /* 单用户/内存盘：装成功 */
    case LNX_CHOWN:
    case LNX_LCHOWN:
    case LNX_FCHOWNAT:
        /* chown 家族：MFS 无属主位，存在性校验后装成功（同 chmod） */
        {
            const char *cp = (nr == LNX_CHOWN) ? (const char *)a1
                           : (nr == LNX_LCHOWN) ? (const char *)a1
                           : (const char *)a2;
            return (u64)vfs_access(cp, 0);
        }
    case LNX_UMOUNT2:
    case LNX_MOUNT:
    case LNX_PIVOT_ROOT:
    case LNX_CHROOT:
    case LNX_REBOOT:
    case LNX_SWAPON:
    case LNX_SWAPOFF:
    case LNX_ACCT:
    case LNX_IOPERM:
    case LNX_IOPL:
    case LNX_SETHOSTNAME:
    case LNX_SETDOMAINNAME:
    case LNX_SETTIMEOFDAY:
    case LNX_CLOCK_SETTIME:
    case LNX_ADJTIMEX:
    case LNX_CLOCK_ADJTIME:
    case LNX_PTRACE:
    case LNX_SYSLOG:
    case LNX_SETNS:
    case LNX_UNSHARE:
    case LNX_PROCESS_VM_READV:
    case LNX_PROCESS_VM_WRITEV:
    case LNX_KCMP:
    case LNX_FANOTIFY_INIT:
    case LNX_FANOTIFY_MARK:
        return (u64)-1;                      /* -EPERM：真 Linux 同款口径 */
    case LNX_TIME: {
        /* time(t)：墙钟秒（gettimeofday 的整数版） */
        u64 wall = rtc_wall_secs();
        if (a1) *(u64 *)a1 = wall;
        return wall;
    }
    case LNX_CLOCK_GETRES:
        /* clock_getres(clk, res)：报真实粒度 10ms（100 tick = 1s） */
        if (a2) { *(u64 *)a2 = 0; *(u64 *)(a2 + 8) = 10000000UL; }
        return 0;
    case LNX_GETRLIMIT: {
        /* getrlimit(res, rlim)：全报无限（glibc 只看数字不较真） */
        if (a2) { *(u64 *)a2 = ~0ULL; *(u64 *)(a2 + 8) = ~0ULL; }
        return 0;
    }
    case LNX_TIMES: {
        /* times(tms)：账本清零，返回开机以来 tick（真 Linux 同款） */
        if (a1) for (int i = 0; i < 32; i++) ((u8 *)a1)[i] = 0;
        return (u64)sys_ticks;
    }
    case LNX_GETRESUID:
    case LNX_GETRESGID: {
        /* getresuid/getresgid(r, e, s)：三个身份一个样。
         * 注意：glibc 的 uid_t/gid_t 是 4 字节，必须按 u32 写——
         * 按 u64 写会覆盖调用者栈上相邻的另一个出参（GTK3 的
         * setuid 检查三个出参紧挨着，被覆盖后 euid 读成 0，
         * 触发 "running setuid" 拒绝初始化）。 */
        u32 uid = (u32)user_current_uid();
        if (a1) *(u32 *)a1 = uid;
        if (a2) *(u32 *)a2 = uid;
        if (a3) *(u32 *)a3 = uid;
        return 0;
    }
    case LNX_GETPGID:
    case LNX_GETPGRP:
    case LNX_SETSID:
    case LNX_GETSID: {
        /* 进程组家族：单进程组，组长 pid 就是答案 */
        struct proc *p = (struct proc *)proc_cur();
        return p ? (u64)p->pid : 1;
    }
    case LNX_TKILL:
        /* tkill(tid, sig)：单线程模型 tid==pid，按 kill 办 */
        return (u64)proc_do_kill(a1, a2);
    case LNX_PAUSE: {
        /* pause()：挂起等信号，来了回 -EINTR（真 Linux 同款） */
        struct proc *p = (struct proc *)proc_cur();
        for (;;) {
            if (p && p->pending_sig) return (u64)-4;   /* -EINTR */
            asm volatile("sti");
            asm volatile("hlt");
        }
    }
    case LNX_RT_SIGPENDING:
        /* sigpending(set)：掩码恒空 */
        if (a1) *(u64 *)a1 = 0;
        return 0;
    case LNX_RT_SIGSUSPEND:
    case LNX_RT_SIGTIMEDWAIT:
        return (u64)-4;                      /* -EINTR：没有挂起信号可等 */
    case LNX_GETITIMER: {
        /* getitimer(which, val)：没有间隔定时器，清零 */
        if (a2) { *(u64 *)a2 = 0; *(u64 *)(a2 + 8) = 0;
                  *(u64 *)(a2 + 16) = 0; *(u64 *)(a2 + 24) = 0; }
        return 0;
    }
    case LNX_GETPRIORITY:
        return 0;                            /* nice 0（glibc 自己减 20） */
    case LNX_SCHED_GETAFFINITY: {
        /* sched_getaffinity(pid, len, mask)：报 1 颗 CPU */
        if (a3 && a2 >= 8) { *(u64 *)a3 = 1; return 8; }
        return (u64)-22;
    }
    case LNX_SCHED_GETPARAM:
        if (a3) *(u32 *)a3 = 0;
        return 0;
    case LNX_SCHED_GETSCHEDULER:
        return 0;                            /* SCHED_OTHER */
    case LNX_SCHED_GET_PRIORITY_MAX:
    case LNX_SCHED_GET_PRIORITY_MIN:
        return 0;
    case LNX_SCHED_RR_GET_INTERVAL:
        if (a3) { *(u64 *)a3 = 0; *(u64 *)(a3 + 8) = 0; }
        return 0;
    case LNX_CAPGET: {
        /* capget(hdr, data)：能力账本清零（无特权能力） */
        if (a2) { *(u64 *)a2 = 0; *(u64 *)(a2 + 8) = 0; }
        return 0;
    }
    case LNX_GETCPU:
        if (a1) *(u32 *)a1 = 0;
        if (a2) *(u32 *)a2 = 0;
        return 0;
    case LNX_PRCTL: {
        /* prctl(option, ...)：认 PR_SET_NAME(15)/PR_GET_NAME(16)，
           其余装没事（glibc 问 dumpable 之类给个 1） */
        static char prname[16];
        if (a1 == 15) {                      /* PR_SET_NAME */
            const char *s = (const char *)a2;
            for (int i = 0; i < 16; i++) prname[i] = s[i];
            prname[15] = 0;
            return 0;
        }
        if (a1 == 16) {                      /* PR_GET_NAME */
            char *s = (char *)a2;
            for (int i = 0; i < 16; i++) s[i] = prname[i];
            return 0;
        }
        return 0;
    }
    case LNX_STATFS:
    case LNX_FSTATFS: {
        /* statfs(path/fd, buf)：报 tmpfs 口径假账本（x86-64 共 120 字节）。
           buf 都是第 2 参（statfs 的 a1 是路径，fstatfs 的 a1 是 fd）。 */
        u8 *b = (u8 *)a2;
        for (int i = 0; i < 120; i++) b[i] = 0;
        *(u64 *)(b + 0) = 0x01021994UL;      /* f_type = TMPFS_MAGIC */
        *(u64 *)(b + 8) = 4096;              /* f_bsize */
        *(u64 *)(b + 16) = 0x10000;          /* f_blocks */
        *(u64 *)(b + 24) = 0x8000;           /* f_bfree */
        *(u64 *)(b + 32) = 0x8000;           /* f_bavail */
        *(u64 *)(b + 40) = 0x10000;          /* f_files */
        *(u64 *)(b + 48) = 0x8000;           /* f_ffree */
        *(u32 *)(b + 96) = 255;              /* f_namelen */
        *(u32 *)(b + 104) = 4096;            /* f_frsize */
        return 0;
    }
    case LNX_GETDENTS: {
        /* getdents(fd, dirp, count)：32 位目录项。真 Linux 的
           struct linux_dirent {u64 ino; u64 off; u16 reclen;
           char name[]; u8 pad; u8 type}，reclen 按 8 对齐。
           借 64 位版取数再逐项翻译（64 位版 d_type 在 +18、
           名字在 +19，见 vfs_getdents64）。 */
        static u8 gd32b[4096];
        long n = vfs_getdents64((int)a1, gd32b, sizeof(gd32b));
        if (n <= 0) return (u64)n;
        u8 *out = (u8 *)a2;
        u64 used = 0, pos = 0;
        while (pos < (u64)n) {
            u64 ino  = *(u64 *)(gd32b + pos);
            u64 off  = *(u64 *)(gd32b + pos + 8);
            u16 rlen = *(u16 *)(gd32b + pos + 16);
            u8  type = gd32b[pos + 18];
            const char *nm = (const char *)(gd32b + pos + 19);
            u64 nlen = 0;
            while (nm[nlen]) nlen++;
            u64 olen = (20 + nlen + 7) & ~7ULL;   /* 头 18 + 名字 + pad/type + 对齐 */
            if (used + olen > a3) break;
            *(u64 *)out = ino;
            *(u64 *)(out + 8) = off;
            *(u16 *)(out + 16) = (u16)olen;
            for (u64 i = 0; i <= nlen; i++) out[18 + i] = (u8)nm[i];
            out[18 + nlen + 1] = type;       /* pad 后跟 d_type */
            used += olen;
            pos += rlen;
        }
        return used ? (u64)used : (u64)-22;  /* -EINVAL：缓冲太小 */
    }
    case LNX_PREADV:
    case LNX_PREADV2: {
        /* preadv/preadv2(fd, iov, iovcnt, offset)：定偏移散读
           （preadv2 的第 5 参 flags 在 r8，忽略） */
        u64 off = a4;
        u64 total = 0;
        for (u64 i = 0; i < a3; i++) {
            const u64 *iov = (const u64 *)a2 + i * 2;
            if (!iov[1]) continue;
            long r = vfs_pread((int)a1, (void *)iov[0], (u32)iov[1], off);
            if (r <= 0) break;
            total += (u64)r;
            off += (u64)r;
            if ((u32)r < iov[1]) break;
        }
        return total;
    }
    case LNX_PWRITEV:
    case LNX_PWRITEV2: {
        /* pwritev/pwritev2(fd, iov, iovcnt, offset)：定偏移聚写 */
        u64 off = a4;
        u64 total = 0;
        for (u64 i = 0; i < a3; i++) {
            const u64 *iov = (const u64 *)a2 + i * 2;
            if (!iov[1]) continue;
            long w = vfs_pwrite((int)a1, (const void *)iov[0], (u32)iov[1], off);
            if (w <= 0) break;
            total += (u64)w;
            off += (u64)w;
            if ((u32)w < iov[1]) break;
        }
        return total;
    }
    case LNX_COPY_FILE_RANGE: {
        /* copy_file_range(fd_in, off_in*, fd_out, off_out*, len, flags)：
           内核态搬字节；len 是第 5 参（用户 r8 = frame[7]） */
        static u8 cfrb[4096];
        u64 len = frame[7];
        u64 done = 0;
        while (done < len) {
            u32 chunk = (len - done) > 4096 ? 4096 : (u32)(len - done);
            long r;
            if (a2) r = vfs_pread((int)a1, cfrb, chunk, *(u64 *)a2 + done);
            else    r = vfs_read((int)a1, cfrb, chunk);
            if (r <= 0) break;
            long w;
            if (a4) w = vfs_pwrite((int)a3, cfrb, (u32)r, *(u64 *)a4 + done);
            else    w = vfs_write((int)a3, cfrb, (u32)r);
            if (w <= 0) break;
            done += (u64)w;
            if ((u32)r < chunk) break;
        }
        if (a2) *(u64 *)a2 += done;
        if (a4) *(u64 *)a4 += done;
        return (u64)done;
    }
    case LNX_SENDMSG: {
        /* sendmsg(fd, msghdr, flags)：按 iovec 聚发（socket 走 TCP，
           其余 fd 逐段 vfs_write）。msghdr：+0 名字 +16 iov +24 iovlen */
        const u64 *mh = (const u64 *)a2;
        const u64 *iov = (const u64 *)mh[2];
        u64 iovlen = mh[3], total = 0;
        int is_sock = (int)a1 >= 100 && (int)a1 < 104;
        if (is_sock && sock_slot((int)a1) < 0) return (u64)-9;
        for (u64 i = 0; i < iovlen; i++) {
            if (!iov[i * 2 + 1]) continue;
            if (is_sock) {
                if (tcp_send((const u8 *)iov[i * 2], (u32)iov[i * 2 + 1]) != 0)
                    break;
                total += iov[i * 2 + 1];
            } else {
                long w = vfs_write((int)a1, (const void *)iov[i * 2], (u32)iov[i * 2 + 1]);
                if (w <= 0) break;
                total += (u64)w;
            }
        }
        return total;
    }
    case LNX_RECVMSG: {
        /* recvmsg(fd, msghdr, flags)：按 iovec 散收（只填第一段，
           和 readv 的 socket 口径一致）。msghdr：+0 名字 +8 名长
           +16 iov +24 iovlen。
           v1.78：UDP socket 走收包环（musl res_msend 收 DNS 回包
           就是 recvmsg——之前掉进 tcp_recv 等超时，getaddrinfo
           直接 EAI_AGAIN）。 */
        const u64 *mh = (const u64 *)a2;
        const u64 *iov = (const u64 *)mh[2];
        if (!iov || !mh[3] || !iov[1]) return (u64)-22;
        if ((int)a1 >= 100 && (int)a1 < 104) {
            int s = sock_slot((int)a1);
            if (s < 0) return (u64)-9;
            if (sock_type[s] == 2)
                return (u64)udp_sock_recv_core(s, (u8 *)iov[0], (u32)iov[1],
                                               mh[0], mh[1]);
            int r = tcp_recv((u8 *)iov[0], (u32)iov[1], 500);
            if (r > 0) return (u64)r;
            if (r == 0) return 0;
            return (u64)-11;
        }
        return (u64)vfs_read((int)a1, (void *)iov[0], (u32)iov[1]);
    }
    case LNX_SOCKETPAIR: {
        /* socketpair(domain, type, proto, sv)：拿管道凑一对——
           读写语义和 AF_UNIX 流式套接字对得上。真 socketpair 两端
           对称，管道却分读写端；把 fd 对调（sv[0]=写端、sv[1]=读端），
           常见的"写 0 读 1"用法才通。 */
        long r = vfs_pipe((int *)a4);
        if (r == 0) {
            int *sv = (int *)a4;
            int t = sv[0]; sv[0] = sv[1]; sv[1] = t;
        }
        return (u64)r;
    }
    case LNX_FACCESSAT2:
        /* faccessat2(dirfd, path, mode, flags)：dirfd/flags 忽略 */
        return (u64)vfs_access((const char *)a2, (int)a3);
    case LNX_UMASK: {
        /* umask(mask)：返回旧掩码、记新掩码（单进程全局一份） */
        static int umask_cur = 022;
        int old = umask_cur;
        umask_cur = (int)(a1 & 0777);
        return (u64)old;
    }
    case LNX_MLOCK:
    case LNX_MLOCK2:
    case LNX_MLOCKALL:
    case LNX_MUNLOCK:
    case LNX_MUNLOCKALL:
        return 0;                            /* 没有换页，锁不住也丢不了 */
    case LNX_VFORK:
        /* vfork：没有共享地址空间的戏法，按 fork 办（glibc 的
           CLONE_VFORK 走 clone 号，到不了这） */
        return (u64)proc_do_fork(frame);

    /* ---- v1.74：XHG 扩展 502 号——用户态帧缓冲 fbdev ----
     * （500/501 已被 DNS/TLS 后门占用，顺延）
     * op0 查询：a2 = fbinfo{magic,bpp,w,h,pitch}，设备分辨率 1920x1080x32。
     * op1 blit：a2=x a3=y a4=w 第5参(r8)=h 第6参(r9)=buf，整块上屏。
     * 用户程序在自家内存画好一帧，内核代拷上屏——显存不进用户
     * 页表，KPTI 和恒等映射都不用动。 */
    case 502: {
        if (a1 == 0) {
            struct fbinfo_u {
                u32 magic, bpp, w, h, pitch;
            } *q = (struct fbinfo_u *)a2;
            u32 w, h, p;
            gfx_dev_info(&w, &h, &p);
            q->magic = 0x58474642;           /* 'XGFB' */
            q->bpp = 32; q->w = w; q->h = h; q->pitch = p;
            return 0;
        }
        if (a1 == 1) {
            u32 bw = (u32)a4, bh = (u32)frame[7];
            const u32 *buf = (const u32 *)frame[6];
            if (bw > 4096 || bh > 4096) return (u64)-22;
            u64 bytes = (u64)bw * bh * 4;
            if ((u64)buf < 0x200000UL ||
                (u64)buf + bytes > 0x3600000UL) {
                /* v1.89.68 [gfw] blit 拒单留痕：r18967tx r1 野 src
                 * （0x4080a42，VA 无人区）若从本门进，此处必留
                 * x/y/w/h/buf 现场；门被绕过（执行脱轨直坠 gfx_blit）
                 * 则本行缺席——与 [txt] 文本金丝雀对账，定「参数链
                 * 垃圾」vs「野写脱轨」。限 20 行防洪流刷屏。 */
                static u8 gfw_n;
                if (gfw_n < 20) {
                    gfw_n++;
                    serial_puts("[gfw] x="); serial_putint((int)a2);
                    serial_puts(" y="); serial_putint((int)a3);
                    serial_puts(" w="); serial_putint((int)bw);
                    serial_puts(" h="); serial_putint((int)bh);
                    serial_puts(" buf="); serial_puthex64((u64)buf);
                    serial_puts(" t="); serial_putint((int)sched_cur_task());
                    serial_puts("\n");
                }
                return (u64)-14;   /* -EFAULT */
            }
            return (u64)gfx_blit((int)a2, (int)a3, (int)bw, (int)bh, buf);
        }
        /* v1.75 山④：op2 读键（非阻塞）——app 前台跑时 shell 不在收键，
         * 键盘队列天然归 widget 程序；返回 0~255 键值，无键 -1。
         * （1=↑ 2=↓ 与内核约定一致，退格 8、回车 10、ESC 27） */
        if (a1 == 2) {
            int c = kbd_getchar();
            return (u64)(long)c;
        }
        /* v1.75 山④：op3 鼠标轮询——a2 = {s16 dx, s16 dy, u8 btn, u8 pad}
         * 先喂包再取累计位移（取完清零），btn bit0=左 bit1=右 */
        if (a1 == 3) {
            struct { short dx, dy; unsigned char btn, pad; } *m = (void *)a2;
            int dx, dy;
            mouse_poll();
            mouse_delta(&dx, &dy);
            m->dx = (short)dx; m->dy = (short)dy;
            m->btn = (unsigned char)mouse_btn();
            m->pad = 0;
            return 0;
        }
        return (u64)-22;                     /* -EINVAL */
    }
    default:
        return (u64)-38;                     /* -ENOSYS：还没这功能 */
    }
}

/* 对外入口：先翻译，返回前查一遍信号（v1.18 信号边界）。
 * 致命信号在这里了断进程：主进程回 shell（exit 魔数），
 * 子进程变僵尸不返回。 */
u64 sysc_log[256];
int sysc_log_i;
u64 linux_syscall(u64 nr, u64 a1, u64 a2, u64 a3, u64 a4, u64 *frame) {
    /* v1.91：SMAP 收口——syscall 直接解引用用户指针，入口开 AC 出口收；
     * AC 随各执行流 EFLAGS 走，调度切换不串味。 */
    asm volatile("stac");
    dbg_last_sysc = nr;
    int li = sysc_log_i++ & 255;         /* 调试：环形记录调用号 */
    sysc_log[li] = nr;
    /* v1.89.83：子进程 syscall 轨迹探针——glxtest 卡点定位（02:23 班
     * r18986c 实锤 glxtest exec 成功后整窗零退出零 [open]，卡在用户态
     * 还是某个不打印的 syscall 待判）。只打「非主进程非线程」的进程
     * （如火狐 exec 出来的 glxtest），火狐主进程与线程不打，量可控。 */
    {
        struct proc *sc_p = proc_cur();
        if (sc_p && !sc_p->is_main && !sc_p->is_thread) {
            serial_puts("[sc] p="); serial_putint(sc_p->pid);
            serial_puts(" n="); serial_putint((int)nr); serial_puts("\n");
        }
    }
    u64 ret = syscall_dispatch(nr, a1, a2, a3, a4, frame);
    /* v1.30：信号边界——先投用户 handler（可能改写现场直接进
     * handler），再查致命（老路，可能返回 EXIT 魔数回 shell） */
    ret = proc_signal_boundary(frame, ret);
    asm volatile("clac");
    return ret;
}
