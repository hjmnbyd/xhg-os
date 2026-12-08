/* ============================================================
 * MiniOS v1.18 — 进程家族：fork / exec / wait / exit + 信号
 * 以前兼容层是「单程序模型」：同一时刻只有一份用户程序，
 * exit 直接回 shell。这一版引入真正的进程：
 *   - 主程序（shell 启动的）= 42 号进程，仍跑在 shell 任务上；
 *   - fork 出的子进程各占一个调度槽，有独立内核栈、独立页表
 *     （用户区虚拟地址不变，物理页整块拷到 0x3700000 起，
 *      靠 CR3 切换地址空间——和真 Linux 同一个思路）；
 *   - wait 阻塞等子进程变僵尸，收尸拿退出码；
 *   - execve 换掉自己的用户程序（改写 syscall 现场直接进新程序）；
 *   - kill 发信号，致命信号在系统调用返回或时钟中断时了断进程
 *     （默认处置：没有用户态 handler，SIGKILL/SIGTERM 等都致命）。
 *
 * 内存布局（QEMU 128MB，v1.71）：
 *   0x200000~0x3600000 用户区（主进程物理 = 虚拟恒等映射，52MB 整块）
 *   0x3600000~0x3608000 子进程页表+影子（PML4/PDPT/PD/PT1/PT2 + 影子三页）
 *   0x3700000~0x3B00000 子进程用户页的物理副本（一次一个，4MB）
 *   0x3E00000~0x4000000 内核堆（pd[31]，所有地址空间共享）
 * ============================================================ */
#include "kernel.h"

#define NPROC_SLOTS     4
#define USER_COPY_BASE  0x3700000UL   /* v1.71：副本区 4MB（物理上低于 KASLR 下限） */
#define CHILD_PT_BASE   0x3600000UL   /* v1.71：子页表 5 页 + 影子 3 页 */
#define KSTACK_SIZE     16384u

static struct proc proc_table[NPROC_SLOTS];
static struct proc *curp = 0;
static int next_pid = 43;
static int copy_in_use = 0;      /* 0x3700000 那 4MB 副本区，一次只借一个子进程 */

static int str_eq_p(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

/* user.asm 的 syscall 桩从这两个全局量取「当前进程」的内核栈和 rsp 槽 */
u64 *cur_ursp_slot = 0;
u64 cur_kstack_top = 0;

static u64 cur_cr3 = 0;          /* 当前装着的页表，0 = 还没记 */

/* ---- MSR（FS.base 存 TLS）——v1.34 起搬到 kernel.h，vm.c 也要用 ---- */
#define MSR_FS_BASE 0xC0000100UL

void *proc_cur(void) { return curp; }
int proc_cur_is_main(void) { return curp && curp->is_main; }

/* ---- v1.70：进程工作目录（chdir/getcwd/相对路径解析）----
 * 主进程建档时落 "/"，fork 照抄父进程；相对路径在 VFS 入口
 * 由 path_abs() 拼成绝对路径再进 MFS。 */
void proc_cwd_set(struct proc *p, const char *path) {
    if (!p) return;
    int i = 0;
    for (; path[i] && i < 47; i++) p->cwd[i] = path[i];
    p->cwd[i] = 0;
}

const char *proc_cwd_get(struct proc *p) {
    return (p && p->cwd[0]) ? p->cwd : "/";
}

/* v1.70：pid 枚举（procfs /proc 根目录列目录项用）。
 * 返回 > prev 的最小存活 pid，没有返回 0。 */
int proc_pid_after(int prev) {
    for (int i = 0; i < NPROC_SLOTS; i++) {
        struct proc *p = &proc_table[i];
        if (p->used && (p->state == P_RUN || p->state == P_ZOMBIE) && p->pid > prev)
            return p->pid;
    }
    return 0;
}

/* v1.70：按 pid 找进程档案（procfs /proc/N/stat 内容用），没有返回 0 */
void *proc_by_pid(int pid) {
    for (int i = 0; i < NPROC_SLOTS; i++)
        if (proc_table[i].used && proc_table[i].pid == pid) return &proc_table[i];
    return 0;
}

/* v1.83：待落账的 exe 路径——shell 在 linux_exec 前写入，
 * proc_create_main 清账后落到新主进程档案上。
 * v1.82 的 bug：shell 直接写 proc_cur()->exe_path，而 proc_cur()
 * 就是主进程档案（proc_table[0]），紧接着 proc_create_main 的
 * 清账一行把它抹了——firefox readlink 拿到空路径回 EINVAL，
 * 照旧报 Couldn't find the application directory。 */
char proc_pending_exe[64];

/* ---- 主进程登记（linux_exec 调，重复跑 linux2 也不炸） ---- */
void proc_create_main(void) {
    struct proc *p = &proc_table[0];
    if (!p->used) {
        p->pid = 42;
        next_pid = 43;
    }
    p->used = 1; p->state = P_RUN;
    p->parent_pid = 0; p->is_main = 1;
    p->cr3 = 0x1000UL;           /* stage2 建的页目录链 */
    p->cr3_user = kpti_shadow_main();  /* v1.60 KPTI：用户影子 */
    p->kstack_base = 0;          /* 主进程用全局 syscall 栈，不单独分配 */
    p->kstack_top = sysc_krsp;
    p->fs_base = 0;
    p->exit_code = 0; p->killed_sig = 0; p->pending_sig = 0;
    p->sig_blocked = 0; p->sig_pending = 0;
    proc_cwd_set(p, "/");        /* v1.70：主进程从根目录起家 */
    p->exe_path[0] = 0;          /* v1.82：exe 路径清账，别把上一程序的路径漏给下一个 */
    if (proc_pending_exe[0]) {   /* v1.83：清完账再落新账（ffx 预写的路径） */
        int pi = 0;
        while (proc_pending_exe[pi] && pi < 63) {
            p->exe_path[pi] = proc_pending_exe[pi]; pi++;
        }
        p->exe_path[pi] = 0;
        proc_pending_exe[0] = 0; /* 一次性：落完就清，别漏给下一个程序 */
    }
    proc_sig_reset(p);           /* v1.30：主进程 handler 全默认 */
    vfs_proc_init(p);            /* v1.19：fd 表 0/1/2 接控制台 */
    curp = p;
    cur_ursp_slot = &p->ursp;
    cur_kstack_top = p->kstack_top;
    sched_task0_set_proc(p);     /* v1.67：主进程档案挂到 shell 任务——
                                  * 不挂的话调度器「档案没变就不切」会把
                                  * 主进程现场漏在切换之外（TLS 被清 0） */
}

/* ---- 调度器换人时切上下文：CR3 / FS.base / 内核栈 / rsp 槽 ----
 * prev/next 为 0 表示内核任务（shell、心跳）。
 * v1.18 修复：主进程（42 号）跑在 shell 任务上，而 shell/心跳
 * 切换极频繁——以前把 FS.base 一律清 0、curp 清 0、rsp 槽指回
 * 全局格，等于每几毫秒就把 glibc 程序的 TLS 拆一次：printf 里
 * 一碰 %fs: 就读出 0xFFFFFFFFFFFFFFC0 当场页故障。现在切回
 * 内核任务时按「shell 任务的住户 = 主进程」恢复档案。 */
void proc_switch_context(void *prev, void *next) {
    struct proc *p = (struct proc *)prev, *n = (struct proc *)next;
    if (p) p->fs_base = rdmsr(MSR_FS_BASE);      /* 存旧的 TLS */
    u64 ncr3 = n ? n->cr3 : 0x1000UL;
    if (ncr3 != cur_cr3) {
        asm volatile("mov %0, %%cr3" :: "r"(ncr3));   /* 换页表顺带刷 TLB */
        cur_cr3 = ncr3;
    }
    /* v1.60 KPTI：同步切换锚点——进内核桩换 kpti_kcr3，回用户桩换 kpti_ucr3 */
    kpti_kcr3 = ncr3;
    struct proc *host = n ? n : (proc_table[0].used ? &proc_table[0] : 0);
    kpti_ucr3 = host ? host->cr3_user : kpti_shadow_main();
    wrmsr(MSR_FS_BASE, host ? host->fs_base : 0);
    cur_ursp_slot = host ? &host->ursp : (u64 *)&sysc_ursp;
    cur_kstack_top = host ? host->kstack_top : sysc_krsp;
    curp = host;
}

/* ---- 子进程页表：内核部分照抄，用户区指到副本区 ---- */
static u64 build_child_cr3(void) {
    u64 pml4 = CHILD_PT_BASE, pdpt = CHILD_PT_BASE + 0x1000;
    u64 pd   = CHILD_PT_BASE + 0x2000;
    u64 pt1  = CHILD_PT_BASE + 0x3000;   /* 用户 0x200000~0x400000 → 物理 0x3700000~0x3900000 */
    u64 pt2  = CHILD_PT_BASE + 0x4000;   /* 用户 0x400000~0x600000 → 物理 0x3900000~0x3B00000 */
    for (u64 base = CHILD_PT_BASE; base < CHILD_PT_BASE + 0x5000; base += 0x1000)
        for (int j = 0; j < 512; j++) ((u64 *)base)[j] = 0;

    ((u64 *)pml4)[0] = pdpt | 0x007;                 /* P|RW|USER（与父一致） */
    ((u64 *)pdpt)[0] = pd | 0x007;
    ((u64 *)pdpt)[3] = ((u64 *)0x2000UL)[3];         /* 网卡 MMIO 段照抄父的 */

    u64 *PD = (u64 *)pd;
    PD[0] = 0x83UL;                                  /* 低 2MB 恒等大页（信箱/VGA/字体/UPT） */
    /* v1.71：内核挪到 0x4000000，三张 supervisor-only 细页表共享 */
    PD[32] = 0x3D000UL | 0x003;                      /* v1.73：PT 区上挪 */
    PD[33] = 0x3E000UL | 0x003;                      /* 内核 0x4200000~0x4400000 */
    PD[34] = 0x3F000UL | 0x003;                      /* 内核 0x4400000~0x4600000 */
    PD[1] = pt1 | 0x007;
    PD[2] = pt2 | 0x007;
    PD[31] = ((u64 *)0x3000UL)[31];                  /* 内核堆（pd[31]）共享 */
    /* v1.34 修复：子页表自己（物理 0x3600000+）在子空间也得摸得到——
       vm_user_reset/protect 要按当前 CR3 改子页表，不共享 pd[27]
       的大页，子进程 execve 第一步就 PAGE FAULT。 */
    PD[27] = ((u64 *)0x3000UL)[27];
    /* v1.71 补课：子页表和栈副本搬到了 0x3B00000+（pd[29] 管段），
       子 CR3 里也得挂上恒等大页，vm 系函数在子空间才能改到
       自己的页表（实测 execve 路径写 0x3B10000 #PF 停机）。 */
    PD[28] = ((u64 *)0x3000UL)[28];
    PD[29] = ((u64 *)0x3000UL)[29];
    /* v1.34：权限位跟父进程走（W^X）——父的程序代码页只读可执行、
       数据页可写禁执行，子进程原样继承（物理页换成副本区的） */
    u64 *pu1 = (u64 *)0x100000UL, *pu2 = (u64 *)0x101000UL;
    for (int i = 0; i < 512; i++) {
        ((u64 *)pt1)[i] = (USER_COPY_BASE + (u64)i * 0x1000) |
                          (pu1[i] & 0x8000000000000FFFUL);
        ((u64 *)pt2)[i] = (USER_COPY_BASE + 0x200000UL + (u64)i * 0x1000) |
                          (pu2[i] & 0x8000000000000FFFUL);
    }

    /* v1.71 补课：用户区扩成 52MB 后，4MB 副本只盖住 0x200000~0x600000，
     * 而栈已搬到 0x35F0000~0x35FF000、动态程序的 libc 在 0x800000+——
     * 子进程一回用户态就踩空（实测 child_trampoline 的 push rax 写栈页
     * #PF，处理时二次故障 #DF 三重重启进救援）。补齐两段：
     *   pd[3..25]（0x600000~0x3400000）：照抄父的细页表——恒等共享，
     *     父子共用 libc 和 brk 大数据（页表各抄一份，改权限互不干扰）；
     *   pd[26]（0x3400000~0x3600000）：照抄后把栈 15 页换成私有副本
     *     （0x3B00000 起）——父子栈各自长，不能共用。
     * 副本区顶 0x3B00000~0x3E00000（内核堆下面）是现成空地，内核经
     * stage2 的恒等大页（pd[27..]）直接摸得到。 */
    u64 *cpt = (u64 *)0x3B10000UL;               /* 24 张子 PT：pd[3..26] */
    for (int t = 2; t <= 25; t++) {
        u64 *src = (u64 *)(0x100000UL + (u64)t * 0x1000);    /* 父 UPT[t] */
        u64 *dstp = cpt + (t - 2) * 512;
        for (int j = 0; j < 512; j++) dstp[j] = src[j];
        PD[t + 1] = (u64)dstp | 0x007;           /* P|RW|USER */
    }
    /* 栈 15 页拷到 0x3B00000，pd[26] 的对应项换成私有物理页（权限照抄） */
    u64 *pt26 = cpt + 24 * 512;
    u64 *pu26 = (u64 *)(0x100000UL + 25 * 0x1000);           /* 父 UPT[25] */
    for (int j = 0; j < 512; j++) pt26[j] = pu26[j];
    for (int k = 0; k < 15; k++) {
        u64 sva = 0x35F0000UL + (u64)k * 0x1000;
        u64 *ss = (u64 *)sva, *sd = (u64 *)(0x3B00000UL + (u64)k * 0x1000);
        for (int j = 0; j < 512; j++) sd[j] = ss[j];
        int idx = (int)((sva >> 12) & 0x1FF);
        pt26[idx] = (u64)sd | (pt26[idx] & 0x8000000000000FFFUL);
    }
    PD[26] = (u64)pt26 | 0x007;
    /* v1.79 M5：B 区页目录项照抄父（2MB 大页或已分裂细页表共享）——
     * 火狐 fork 出的子进程要接着用父 mmap 进来的大块内存。
     * 已知限制：细页表父子共用一份，改权限互相看得见（无 COW）。 */
    {
        u64 ubhi = vm_region_b_hi();
        if (ubhi) {
            u64 *par = (u64 *)0x3000UL;
            for (u64 i = 0x8000000UL >> 21; i < (ubhi >> 21); i++)
                PD[i] = par[i];
        }
    }
    return pml4;
}

/* ---- fork：整块拷用户区 → 建页表 → 画子进程现场 ---- */
long proc_do_fork(u64 *pframe) {
    struct proc *cp = curp;
    if (!cp) return (long)-1;                    /* 没进程档案（裸 linux 程序）不支持 */
    if (copy_in_use) return (long)-11;           /* -EAGAIN：副本区借出去了 */
    int ps = -1;
    for (int i = 1; i < NPROC_SLOTS; i++)
        if (!proc_table[i].used && !proc_table[i].kstack_base) { ps = i; break; }
    if (ps < 0) return (long)-11;
    if (sched_free_slot() < 0) return (long)-11;

    copy_in_use = 1;
    /* 4MB 逐 8 字节拷贝（关中断状态下跑，约几十毫秒） */
    u64 *src = (u64 *)0x200000UL, *dst = (u64 *)USER_COPY_BASE;
    for (u32 i = 0; i < 0x400000UL / 8; i++) dst[i] = src[i];

    struct proc *p = &proc_table[ps];
    u64 cr3 = build_child_cr3();
    p->kstack_base = kmalloc(KSTACK_SIZE);
    if (!p->kstack_base) { copy_in_use = 0; return (long)-12; }

    p->used = 1; p->state = P_RUN;
    p->pid = next_pid++;
    p->parent_pid = cp->pid;
    p->is_main = 0;
    p->cr3 = cr3;
    p->cr3_user = kpti_build_shadow(cr3);  /* v1.60 KPTI：子空间影子 */
    p->kstack_top = (u64)p->kstack_base + KSTACK_SIZE;
    p->fs_base = rdmsr(MSR_FS_BASE);                 /* TLS 原样继承 */
    p->exit_code = 0; p->killed_sig = 0; p->pending_sig = 0;
    /* v1.30：信号状态全继承（handler/restorer/flags/掩码/挂起集），
     * 与真 Linux fork 语义一致 */
    for (int i = 0; i < 32; i++) {
        p->sig_handler[i] = cp->sig_handler[i];
        p->sig_restorer[i] = cp->sig_restorer[i];
        p->sig_flags[i] = cp->sig_flags[i];
    }
    p->sig_blocked = cp->sig_blocked;
    p->sig_pending = cp->sig_pending;
    p->brk_min = cp->brk_min; p->brk_cur = cp->brk_cur; p->brk_max = cp->brk_max;
    p->mmap_cur = cp->mmap_cur;
    proc_cwd_set(p, proc_cwd_get(cp));   /* v1.70：cwd 照抄父进程 */
    vfs_proc_fork(p, cp);        /* v1.19：fd 表照抄，MFS 记录引用数 +1 */

    /* 子进程的 15 寄存器 syscall 现场画在它自己的内核栈顶：
       寄存器照抄父的（含 rbx/rbp/r12-r15——子进程没有内核
       C 函数帮它归还这些，缺了就是垃圾），只有 rax 改成 0
       （fork 在子进程里返回 0）。调度器第一次轮到它时，经
       child_trampoline 弹完这 15 个寄存器直接 sysret 回用户
       态——仿佛它自己刚从 fork 返回。 */
    u64 *f = (u64 *)(p->kstack_top - 15 * 8);
    for (int i = 0; i < 15; i++) f[i] = pframe[i];
    f[12] = 0;                                       /* rax = 0 */
    p->ursp = cp->ursp;                              /* 用户栈原样继承 */

    int slot = sched_add_task(p, (u64)f, (void (*)(void))child_trampoline, "child");
    if (slot < 0) {
        kfree(p->kstack_base); p->kstack_base = 0; p->used = 0;
        copy_in_use = 0;
        return (long)-11;
    }
    return p->pid;
}

/* ---- v1.67：clone 的线程路径（CLONE_VM）----
 * glibc 的 pthread_create 底下走 clone(56)：flags 带 CLONE_VM|
 * CLONE_FS|CLONE_FILES|CLONE_SIGHAND|CLONE_THREAD|CLONE_SYSVSEM|
 * CLONE_SETTLS|CLONE_PARENT_SETTID|CLONE_CHILD_CLEARTID，参数
 * rdi=flags rsi=新栈 rdx=父tid指针 r10=子tid指针 r8=TLS(TCB)。
 * 与 fork 的差别：不拷用户区、不建新页表——cr3/cr3_user 原样
 * 共享，全家看同一份内存；各自领内核栈和调度槽，ursp 用 glibc
 * mmap 好的新栈，FS.base 由内核按 CLONE_SETTLS 装好 TCB。
 * 返回 tid；子线程里 clone 返回 0（rax 槽清零，同 fork）。 */
#define CLONE_VM      0x00000100UL
#define CLONE_SETTLS  0x00080000UL
#define CLONE_PARENT_SETTID 0x00100000UL
#define CLONE_CHILD_CLEARTID 0x00200000UL

long proc_do_clone(u64 flags, u64 newsp, u64 ptidp, u64 ctidp, u64 tls, u64 *frame) {
    struct proc *cp = curp;
    if (!cp) return (long)-1;
    if (!(flags & CLONE_VM)) return proc_do_fork(frame);   /* 无 VM 共享 = 照 fork 办 */
    int ps = -1;
    for (int i = 1; i < NPROC_SLOTS; i++)
        if (!proc_table[i].used && !proc_table[i].kstack_base) { ps = i; break; }
    if (ps < 0) return (long)-11;                          /* -EAGAIN */
    if (sched_free_slot() < 0) return (long)-11;

    struct proc *p = &proc_table[ps];
    p->kstack_base = kmalloc(KSTACK_SIZE);
    if (!p->kstack_base) return (long)-12;                 /* -ENOMEM */

    p->used = 1; p->state = P_RUN;
    p->pid = next_pid++;
    p->parent_pid = cp->pid;
    p->is_main = 0;
    p->is_thread = 1;
    p->tgid = cp->is_main ? cp->pid : cp->tgid;            /* 线程组长 = 主进程 42 */
    p->cr3 = cp->cr3;                                      /* 地址空间原样共享 */
    p->cr3_user = cp->cr3_user;
    p->kstack_top = (u64)p->kstack_base + KSTACK_SIZE;
    p->fs_base = (flags & CLONE_SETTLS) ? tls : cp->fs_base;
    p->child_tidptr = (flags & CLONE_CHILD_CLEARTID) ? ctidp : 0;
    p->exit_code = 0; p->killed_sig = 0; p->pending_sig = 0;
    /* 信号 handler 表照抄（CLONE_SIGHAND 语义：全家共享，这里
     * 各存一份副本，改 handler 不互见——测试程序不中途改，可接受） */
    for (int i = 0; i < 32; i++) {
        p->sig_handler[i] = cp->sig_handler[i];
        p->sig_restorer[i] = cp->sig_restorer[i];
        p->sig_flags[i] = cp->sig_flags[i];
    }
    p->sig_blocked = cp->sig_blocked;
    p->sig_pending = 0;
    /* 堆/mmap 指针照抄：线程栈 glibc 已在主线程 mmap 好，线程
     * 自己不再 mmap（真共享记账留待以后，测试程序够用） */
    p->brk_min = cp->brk_min; p->brk_cur = cp->brk_cur; p->brk_max = cp->brk_max;
    p->mmap_cur = cp->mmap_cur;
    p->mmap_base = cp->mmap_base; p->mmap_top = cp->mmap_top;
    vfs_proc_fork(p, cp);        /* fd 表照抄（引用数 +1，线程退场时还） */

    if (flags & CLONE_PARENT_SETTID && ptidp)
        *(u32 *)ptidp = (u32)p->pid;                       /* glibc 的 tid 就靠这个 */

    /* 15 寄存器现场照抄父的，rax 清 0（clone 在子线程里返回 0），
     * child_trampoline 弹完直接 sysret 回 glibc clone.S 的子路径 */
    u64 *f = (u64 *)(p->kstack_top - 15 * 8);
    for (int i = 0; i < 15; i++) f[i] = frame[i];
    f[12] = 0;                                             /* rax = 0 */
    p->ursp = newsp ? newsp : cp->ursp;

    int slot = sched_add_task(p, (u64)f, (void (*)(void))child_trampoline, "thread");
    if (slot < 0) {
        kfree(p->kstack_base); p->kstack_base = 0; p->used = 0;
        return (long)-11;
    }
    return p->pid;
}

/* ---- v1.75：robust futex 清算（线程退场时调）----
 * glibc 给每个线程登记一条 robust list（set_robust_list）：
 * 链上挂着它锁住还没放的 futex。线程死了锁还占着，等锁的人
 * 就永远醒不来——真内核在线程退场时代走这条链，把 futex 字的
 * 高位打上 OWNER_DIED（0x40000000）并叫醒等待者，glibc 拿到
 * EOWNERDEAD 自己恢复。链表在共享地址空间里，直接解引安全；
 * 最多走 32 个防野链打转。 */
static void proc_robust_release(struct proc *p) {
    if (!p || !p->robust_head) return;
    u64 head = p->robust_head;
    u64 off = *(u64 *)(head + 8);            /* robust_list_head.futex_offset */
    u64 node = *(u64 *)head;                 /* head.list.next */
    for (int i = 0; i < 32 && node; i++) {
        if (node == head) break;             /* 空链：next 指回链头 */
        u32 *fwp = (u32 *)(node + off);
        u32 w = *fwp;
        if ((w & 0x3FFFFFFFUL) == (u32)p->pid) {   /* 锁主 tid 是退场线程本人 */
            *fwp = w | 0x40000000UL;         /* FUTEX_OWNER_DIED */
            futex_wake_addr(fwp, 1);         /* 叫醒等锁的人 */
        }
        node = *(u64 *)node;                 /* robust_list.next */
    }
}

/* ---- v1.67：线程退场（noreturn）----
 * 与子进程退场的差别：没有 wait 来收尸（pthread_join 走 futex），
 * tid 指针清零唤醒 join 的人，档案槽等调度器收尸时顺手释放
 * （proc_task_dead 里 is_thread 分支）。 */
void proc_thread_exit(int code) {
    struct proc *p = curp;
    if (p) {
        proc_robust_release(p);              /* v1.75：先清算锁着没放的 futex */
        if (p->child_tidptr) {
            *(u32 *)p->child_tidptr = 0;                   /* join 的闹钟 */
            /* v1.69：join 的人真阻塞在 futex 上了，得点名叫醒 */
            futex_wake_addr(p->child_tidptr, 1);
        }
        vfs_proc_exit(p);        /* fd 表副本还掉（引用数 -1） */
        p->state = P_ZOMBIE;
        p->exit_code = code;
        p->killed_sig = 0;
        sched_mark_dead();
    }
    for (;;) { asm volatile("sti"); asm volatile("hlt"); }
}

/* ---- v1.67：主进程退场时收掉全家线程 ----
 * 主进程 exit 回 shell 后，线程任务还挂在调度队列上跑着已死
 * 地址空间的代码——逐个标记死亡，下个 tick 调度器收尸
 * （档案槽也在收尸时释放，这里不动，免得槽位被 fork 抢先复用）。
 * 只动 is_thread 的槽，fork 出来的子进程僵尸照旧等 wait。 */
void proc_kill_threads(void) {
    struct proc *mainp = &proc_table[0];
    if (!mainp->used) return;
    for (int i = 1; i < NPROC_SLOTS; i++) {
        struct proc *p = &proc_table[i];
        if (p->used && p->is_thread && p->tgid == mainp->pid) {
            proc_robust_release(p);          /* v1.75：收全家时也清算 robust 锁 */
            if (p->child_tidptr) {
                *(u32 *)p->child_tidptr = 0;
                futex_wake_addr(p->child_tidptr, 1);   /* v1.69：叫醒 join 的人 */
            }
            vfs_proc_exit(p);
            p->state = P_ZOMBIE;
            p->exit_code = 0;
            sched_kill_by_proc(p);       /* 按档案指针对号，标记任务死亡 */
        }
    }
}

/* ---- v1.69：叫醒等着收尸的爹 ----
 * 子进程变僵尸后调。爹可能正阻塞在 wait4 里（v1.69 起是真
 * 阻塞，不再轮询），不叫它就永远醒不来。 */
static void wake_parent_of(struct proc *p) {
    if (!p || !p->parent_pid) return;
    for (int i = 0; i < NPROC_SLOTS; i++) {
        struct proc *q = &proc_table[i];
        if (q->used && q->pid == p->parent_pid) { sched_wake_proc(q); return; }
    }
}

/* ---- wait4：等子进程变僵尸，收尸拿退出码 ----
 * status 编码与 Linux 一致：正常退出 = code<<8，被信号了断 = 信号号。
 * v1.69：等待改真阻塞——挂 BLOCKED 牌睡大觉，子进程退场时
 * wake_parent_of 叫醒，不再每 tick 醒来空转一遍。 */
long proc_do_wait(u64 wpid, u64 stp) {
    struct proc *cp = curp;
    if (!cp) return (long)-10;                       /* -ECHILD */
    for (;;) {
        int has_child = 0;
        for (int i = 0; i < NPROC_SLOTS; i++) {
            struct proc *p = &proc_table[i];
            if (!p->used || p == cp || p->parent_pid != cp->pid) continue;
            /* x86-64 传参惯例：glibc 传 -1 时 edi 写入会把高位清零，
             * 内核拿到的是 0x00000000FFFFFFFF 而非全 f——必须按 int 解释 */
            int w = (int)wpid;
            if (!(w == 0 || w == -1 || p->pid == w)) continue;
            has_child = 1;
            if (p->state == P_ZOMBIE) {
                if (stp)
                    *(u32 *)stp = p->killed_sig ? (u32)p->killed_sig
                                                : (u32)(p->exit_code << 8);
                u64 cpid = (u64)p->pid;
                copy_in_use = 0;                     /* 副本区还回去 */
                p->used = 0; p->state = P_FREE;
                return (long)cpid;
            }
        }
        if (!has_child) {
            return (long)-10;
        }
        /* 还没退：挂阻塞牌睡一觉，子进程退场会来叫醒
         * （v1.69：调度器不再给睡着的任务排班，现场切走） */
        sched_block("wait4");
        asm volatile("sti");
        asm volatile("hlt");
        /* 等待中自己被致命信号盯上了？就地了断 */
        if (cp->pending_sig) {
            int sig = cp->pending_sig;
            cp->pending_sig = 0;
            if (cp->is_main) {
                user_exit_code = 128 + sig;
                return (u64)SYSC_EXIT_MAGIC;
            }
            vfs_proc_exit(cp);       /* v1.19：fd 表还掉 */
            cp->state = P_ZOMBIE; cp->exit_code = sig; cp->killed_sig = sig;
            sched_mark_dead();
            for (;;) { asm volatile("sti"); asm volatile("hlt"); }
        }
    }
}

/* ---- 子进程 exit 的了断路径（noreturn） ----
 * 变僵尸、标记任务死亡，然后开中断睡大觉——下个时钟中断
 * 调度器收尸（归还内核栈），父进程的 wait 会来收档案。 */
void proc_child_exit(int code) {
    struct proc *p = curp;
    if (p) {
        vfs_proc_exit(p);        /* v1.19：fd 表还掉 */
        p->state = P_ZOMBIE;
        p->exit_code = code;
        p->killed_sig = 0;
        sched_mark_dead();
        wake_parent_of(p);       /* v1.69：叫醒阻塞在 wait4 的爹来收尸 */
    }
    for (;;) { asm volatile("sti"); asm volatile("hlt"); }
}

/* ---- v1.30：信号补全 ----
 * 真 Linux 的信号三件套：sigaction 装 handler、sigprocmask 掩码、
 * rt_sigreturn 回现场。投递点有两个：syscall 返回边界（进程
 * 自己在内核里，改 15 寄存器现场）和时钟中断发现用户态帧
 * （改 iret 帧）。信号帧压在用户栈上，handler 返回经 glibc 的
 * restorer 调 rt_sigreturn，内核从帧里恢复全部现场。
 *
 * 采用的语义（最小正确实现）：
 *  - fork：handler 表/阻塞掩码/挂起集全部继承（同 Linux）；
 *  - execve：handler 全部恢复默认，阻塞掩码保留（同 Linux）；
 *  - 处理期间自动屏蔽本信号（SA_NODEFER 不支持），rt_sigreturn
 *    时从帧里恢复原掩码；
 *  - SIGKILL/SIGSTOP 不可捕获不可阻塞，永远走致命老路；
 *  - SA_RESTORER 必须带（glibc 在 x86-64 上总是带），不带报
 *    -EINVAL——内核没有自己的 sigreturn 蹦床可给。 */

#define SIGKILL_MINIOS 9
#define SIGSTOP_MINIOS 19
#define SA_RESTORER_FLAG 0x04000000UL
#define SA_SIGINFO_FLAG  0x00000004UL
#define SA_NODEFER_FLAG  0x40000000UL
#define SIGFRAME_MAGIC   0x4D494E4F53494700ULL   /* "SIGONMINOS" 味的记号 */

/* 信号帧布局（压在用户栈上，fr[0] 是 handler 的返回地址格）：
 *   fr[0]  retaddr（glibc restorer）
 *   fr[1]  信号号
 *   fr[2]  magic（sigreturn 验明正身）
 *   fr[3..17]   15 个通用寄存器（r15,r14,r13,r12,rbp,rbx,r9,r8,
 *               r10,rdx,rsi,rdi,rax,rcx,r11——syscall 桩顺序）
 *   fr[18] 原用户 rsp
 *   fr[19] 原 RIP
 *   fr[20] 原 RFLAGS
 *   fr[21] 原阻塞掩码（rt_sigreturn 恢复用） */
#define SF_RET     0
#define SF_SIG     1
#define SF_MAGIC   2
#define SF_REGS    3      /* 3..17 */
#define SF_URSP    18
#define SF_RIP     19
#define SF_RFLAGS  20
#define SF_MASK    21
#define SIGFRAME_SZ  (22 * 8 + 128)   /* +128：给 handler 留跳板余量 */

void proc_sig_reset(struct proc *p) {
    for (int i = 0; i < 32; i++) p->sig_handler[i] = 0;
    for (int i = 0; i < 32; i++) p->sig_restorer[i] = 0;
    for (int i = 0; i < 32; i++) p->sig_flags[i] = 0;
    /* 阻塞掩码按 Linux 语义在 exec 后保留，这里不清 */
    p->sig_pending = 0;
}

static int sig_ignored(int s) {
    /* SIGCHLD/SIGWINCH/SIGURG 等默认忽略类 */
    return (s == 17 || s == 20 || s == 21 || s == 22 || s == 23 || s == 28 || s == 30);
}

/* kill：有 handler 的信号挂进 sig_pending 等投递；没有的走老路 */
long proc_do_kill(u64 pid, u64 sig) {
    if (sig == 0) return 0;                          /* 探活 */
    if (sig >= 32) return (long)-22;
    struct proc *target = 0;
    for (int i = 0; i < NPROC_SLOTS; i++) {
        struct proc *p = &proc_table[i];
        if (p->used && p->state == P_RUN && p->pid == (int)pid) { target = p; break; }
    }
    if (!target) return (long)-3;                    /* -ESRCH */
    /* v1.30：装了 handler（且可捕获）的信号走投递路径 */
    if (target->sig_handler[sig] && sig != SIGKILL_MINIOS && sig != SIGSTOP_MINIOS) {
        if (target->sig_handler[sig] == 1) return 0; /* SIG_IGN：直接丢 */
        target->sig_pending |= (1UL << (sig - 1));
        sched_wake_proc(target); /* v1.69：睡着的也要醒来看信号 */
        return 0;
    }
    if (sig_ignored((int)sig)) return 0;
    target->pending_sig = (int)sig;
    sched_wake_proc(target);     /* v1.69：睡着的别睡过头，醒来领信号 */
    return 0;
}

/* 从挂起集里挑一个可投递的：有 handler、没被阻塞。挑不到返回 0。 */
static int pick_deliverable(struct proc *p) {
    u64 cand = p->sig_pending & ~p->sig_blocked;
    if (!cand) return 0;
    for (int s = 1; s <= 31; s++)
        if (cand & (1UL << (s - 1))) return s;
    return 0;
}

/* 在用户栈上搭信号帧并改写现场。regs 是 15 格源现场（syscall 桩
 * 顺序），rip/rflags/ursp 是被中断处的三要素。返回新用户 rsp。 */
static u64 build_sig_frame(struct proc *p, int sig, u64 handler, u64 flags,
                           const u64 *regs, u64 rip, u64 rflags, u64 ursp) {
    u64 fr = (ursp - SIGFRAME_SZ) & ~0xFULL;
    u64 *f = (u64 *)fr;
    f[SF_RET]   = 0;              /* 由 sigaction 的 restorer 填 */
    f[SF_SIG]   = (u64)sig;
    f[SF_MAGIC] = SIGFRAME_MAGIC;
    for (int i = 0; i < 15; i++) f[SF_REGS + i] = regs[i];
    f[SF_URSP]   = ursp;
    f[SF_RIP]    = rip;
    f[SF_RFLAGS] = rflags;
    f[SF_MASK]   = p->sig_blocked;
    /* retaddr：glibc 的 restorer（SA_RESTORER），sigaction 时存
     * 在 handler 格的高位？不——单独记在表旁。这里用 handler 表
     * 同款数组存 restorer：sig_handler 存地址，restorer 存
     * sig_restorer[sig]。 */
    f[SF_RET] = p->sig_restorer[sig];
    /* 处理期间自动屏蔽本信号（SA_NODEFER 不支持），sigreturn 恢复 */
    if (!(flags & SA_NODEFER_FLAG)) p->sig_blocked |= (1UL << (sig - 1));
    return fr;
}

/* syscall 返回边界：先投用户 handler，再查致命（老路）。
 * 返回值直接作为 syscall 的最终返回（可能被改成 EXIT 魔数）。 */
u64 proc_signal_boundary(u64 *frame, u64 ret) {
    struct proc *p = curp;
    if (!p) return ret;
    int sig = pick_deliverable(p);
    if (sig) {
        u64 handler = p->sig_handler[sig];
        u64 flags = p->sig_flags[sig];
        p->sig_pending &= ~(1UL << (sig - 1));
        /* 15 寄存器现场就是桩压的那份；rax 槽此时还是用户进 syscall
         * 前的旧值，syscall 的返回值 ret 才是该记进帧的（syscall
         * 已完成，handler 返回后要物归原主） */
        u64 ursp = p->ursp;
        u64 fr = build_sig_frame(p, sig, handler, flags, frame,
                                 frame[13], frame[14], ursp);
        ((u64 *)fr)[SF_REGS + 12] = ret;     /* 帧里存 syscall 返回值 */
        /* 改写现场：RIP=handler（rcx 槽），rdi=信号号，rax=syscall 返回值 */
        frame[13] = handler;                 /* rcx = sysret 落点 */
        frame[11] = (u64)sig;                /* rdi = 第一参数 */
        if (flags & SA_SIGINFO_FLAG) {
            frame[10] = fr + 22 * 8;         /* rsi = siginfo 简化区（帧尾） */
            frame[9]  = fr;                  /* rdx = ucontext 简化（帧头） */
        }
        frame[12] = ret;                     /* rax：本次 syscall 的返回值 */
        p->ursp = fr;                        /* handler 从帧顶开始跑 */
        return ret;
    }
    /* 老路：致命信号（pending_sig）在边界了断 */
    if (proc_deliver_sig())
        return SYSC_EXIT_MAGIC;
    return ret;
}

/* 时钟中断用户态帧投递：F = rsp-8 的中断现场（F[1..15] 寄存器、
 * F[16..20] iret 帧，isr.asm 压栈顺序）。1 = 已投递。 */
int proc_deliver_user_timer(u64 *F) {
    struct proc *p = curp;
    if (!p || !p->sig_pending) return 0;
    int sig = pick_deliverable(p);
    if (!sig) return 0;
    u64 handler = p->sig_handler[sig];
    u64 flags = p->sig_flags[sig];
    p->sig_pending &= ~(1UL << (sig - 1));
    /* isr.asm 顺序（F[1..15]）：r15,r14,r13,r12,rbp,rbx,r11,r10,
     * r9,r8,rdi,rsi,rdx,rcx,rax —— 与 syscall 桩不同，先抄成桩顺序 */
    static const int isr2stub[15] = {
        0, 1, 2, 3, 4, 5, 8, 9, 7, 12, 11, 10, 14, 13, 6
    };
    u64 regs[15];
    for (int i = 0; i < 15; i++) regs[i] = F[1 + isr2stub[i]];
    u64 ursp = F[19];
    u64 fr = build_sig_frame(p, sig, handler, flags, regs,
                             F[16], F[18], ursp);
    F[16] = handler;                 /* RIP */
    F[11] = (u64)sig;                /* rdi = 第一参数 */
    if (flags & SA_SIGINFO_FLAG) {
        F[12] = fr + 22 * 8;         /* rsi */
        F[13] = fr;                  /* rdx */
    }
    F[19] = fr;                      /* RSP */
    return 1;
}

/* rt_sigreturn：handler 经 restorer 回到这里，用户 rsp 指着
 * 帧+8（ret 已弹）。从帧里恢复全部现场，返回值=原 rax。 */
long proc_do_sigreturn(u64 *frame) {
    struct proc *p = curp;
    if (!p) return (long)-1;
    u64 *f = (u64 *)(p->ursp - 8);
    if (f[SF_MAGIC] != SIGFRAME_MAGIC) return (long)-14;   /* -EFAULT */
    for (int i = 0; i < 15; i++) frame[i] = f[SF_REGS + i];
    p->ursp = f[SF_URSP];
    p->sig_blocked = f[SF_MASK];
    /* RIP/RFLAGS 必须用帧里单独存的：syscall 边界投递时 rcx 恰好
     * 等于 RIP，但时钟中断投递时用户 rcx 是普通寄存器，不是 RIP */
    frame[13] = f[SF_RIP];               /* rcx = sysret 落点 = 原 RIP */
    frame[14] = f[SF_RFLAGS];            /* r11 = 原 RFLAGS */
    /* 返回原 rax——桩会用返回值盖 frame[12]，正好物归原主 */
    return (long)f[SF_REGS + 12];
}

/* ---- execve：换掉自己的用户程序 ----
 * 装新 ELF → 重置堆/mmap → 搭新栈 → 改写 syscall 现场
 * （rcx=入口、r11=rflags、ursp=新栈），翻译官返回后桩照常
 * 弹寄存器 sysret——直接落进新程序的入口。 */
long proc_do_exec(u64 path, u64 *frame) {
    struct proc *p = curp;
    if (!p) return (long)-1;
    /* 路径表：MiniOS 没有目录树，先认这几张熟面孔
       （v1.29：/bin/envdump = 环境变量演示，execve 子进程用） */
    static const char *names[] = { "/bin/hello", "/bin/hello2", "/bin/envdump", 0 };
    static const int lbas[] = { LINUX_PROG2_LBA, LINUX_PROG3_LBA, LINUX_PROGENV_LBA };
    int lba = -1;
    for (int i = 0; names[i]; i++)
        if (str_eq_p((const char *)path, names[i])) { lba = lbas[i]; break; }
    if (lba < 0) { linux_exec_capture_reset(); return (long)-2; }   /* -ENOENT */

    /* 真 execve 给的是全新地址空间；这里把整个用户区清零，
     * 抹掉前一个程序的一切残留——尤其是它的 TLS/TCB：
     * 新程序在自己 arch_prctl 之前继承着旧 FS.base，glibc 的
     * malloc 会先读 fs-0x38（tcache 指针），不清零就会拿到
     * 旧程序的堆块链，拿着陈年指针一走就崩。
     * v1.34 修复：先解锁本地址空间的用户页——fork 来的子进程
     * 继承着父程序的只读代码页，不清锁清零第一步就撞墙。 */
    vm_user_reset();
    for (u64 *q = (u64 *)0x200000UL; q < (u64 *)0x600000UL; q++) *q = 0;

    u64 entry = elf_load_disk(lba);
    if (!entry) { linux_exec_capture_reset(); return (long)-8; }   /* -ENOEXEC */
    proc_sig_reset(p);           /* v1.30：exec 后 handler 全恢复默认（掩码保留） */
    linuxabi_set_brk(elf_brk_end);
    linuxabi_reset_mmap();
    u64 sp = linux_stack_init(entry, elf_phdr_va, elf_phnum);
    linux_exec_capture_reset();   /* v1.29：捕获已用掉，别污染下一次 exec */

    for (int i = 0; i < 13; i++) frame[i] = 0;       /* r15..rax 全清（含被调用者保存寄存器） */
    frame[13] = entry;                               /* rcx = sysret 回的地址 = 入口 */
    frame[14] = 0x202;                               /* r11 = rflags（开中断） */
    p->ursp = sp;
    return 0;                                        /* 桩走正常返回路径 → 新程序 */
}

/* ---- 信号边界：每次系统调用返回前查一次 ----
 * 返回 1 = 进程已了断，调用方（linux_syscall）回 SYSC_EXIT_MAGIC。 */
int proc_deliver_sig(void) {
    struct proc *p = curp;
    if (!p || !p->pending_sig) return 0;
    int sig = p->pending_sig;
    p->pending_sig = 0;
    vfs_proc_exit(p);            /* v1.19：fd 表还掉（主/子都退场） */
    if (p->is_main) {
        user_exit_code = 128 + sig;
        sched_hold(1);
        printf("[proc] pid %d terminated by signal %d\n", p->pid, sig);
        sched_hold(0);
        return 1;
    }
    p->state = P_ZOMBIE; p->exit_code = sig; p->killed_sig = sig;
    sched_mark_dead();
    wake_parent_of(p);           /* v1.69：叫醒阻塞在 wait4 的爹 */
    for (;;) { asm volatile("sti"); asm volatile("hlt"); }
    return 1;
}

/* ---- 时钟中断里的致命信号：把用户态中断帧改道进内核 ----
 * 返回内核栈顶（改道后 trampoline 的 rsp），0 = 没有致命信号。
 * 只处理「被打断在用户态」的帧（CS=0x33）——内核态帧会在
 * 系统调用返回边界自己了断。 */
u64 proc_fatal_trap(void *pv) {
    struct proc *p = (struct proc *)pv;
    if (!p || !p->pending_sig) return 0;
    return p->kstack_top;
}

/* ---- kill_trampoline 的落脚点（noreturn） ---- */
void proc_sig_exit(void) {
    struct proc *p = curp;
    int sig = p ? p->pending_sig : 0;
    if (p) p->pending_sig = 0;
    if (p) vfs_proc_exit(p);     /* v1.19：fd 表还掉（主/子都退场） */
    if (p && p->is_main) {
        user_exit_code = 128 + sig;
        sched_hold(1);
        printf("[proc] pid %d terminated by signal %d\n", p->pid, sig);
        sched_hold(0);
        exit_to_shell();                             /* noreturn：回 shell */
    }
    if (p) {
        p->state = P_ZOMBIE; p->exit_code = sig; p->killed_sig = sig;
        sched_mark_dead();
        wake_parent_of(p);       /* v1.69：叫醒阻塞在 wait4 的爹 */
    }
    for (;;) { asm volatile("sti"); asm volatile("hlt"); }
}

/* ---- 调度器收尸：死任务占的内核栈还回去 ----
 * （进程档案槽不在这里清——僵尸要等 wait 来收，收完
 *   kstack_base 已被这里清 0，槽位才能安全复用。
 *   v1.67：线程没有 wait 来收，档案槽在这里顺手释放——
 *   此时任务已死、tasks[i].proc 已被调度器清 0，槽位
 *   不会被复用中的新进程误伤。） */
void proc_task_dead(void *pv) {
    struct proc *p = (struct proc *)pv;
    if (p && p->kstack_base) {
        kfree(p->kstack_base);
        p->kstack_base = 0;
    }
    if (p && p->is_thread) { p->used = 0; p->state = P_FREE; }
}

/* ---- 每进程的 TLS 同步（linuxabi 的 arch_prctl 用） ---- */
void proc_arch_set_fs(u64 base) { if (curp) curp->fs_base = base; }
