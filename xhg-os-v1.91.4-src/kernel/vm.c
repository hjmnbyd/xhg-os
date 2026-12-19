/* ============================================================
 * MiniOS v1.0 — 页级内存保护
 * stage2 图省事用 2MB 大页铺了 1GB。v1.0 把第一个 2MB
 * （0 ~ 0x200000）换成 4KB 细页：内核代码段 + 只读数据
 * （0x9000 ~ __ro_end）标成只读，谁写就触发 #PF。
 * 页错误处理：写内核只读区 → 打印警报，把现场 RIP 改到
 * 恢复函数，shell 活着回来；其他页错误 → 打印后停机。
 * v1.34 — 用户区 W^X（Write XOR eXecute）：
 * 用户区四个 2MB 大页也换成 4KB 细页，每页单独管权限——
 *   代码段页：只读 + 可执行（写它 = #PF）
 *   数据/栈/堆页：可写 + 禁执行（跳进去 = #PF）
 * 程序装载时按 ELF 段属性上锁（vm_user_protect），换程序
 * 前先全部解锁回默认（vm_user_reset）。NX 位要 EFER.NXE
 * 开了才生效，vm_init 一开始就拧开开关。
 * ============================================================ */
#include "kernel.h"

extern char __ro_end[];          /* 链接脚本：只读区结束边界 */
extern void task_shell(void);   /* 恢复落脚点（noreturn） */

/* v1.67：内核挪到 0x1000000（16MB），三张细页表挂在 PD[8..10]。
   v1.71：内核链接基址再挪到 0x4000000（64MB），细页表挂 PD[32..34]。
   PT 页放 0x3A000~0x3C000——内核装载镜像（0x9000~0x39400）之上
   的空闲 RAM，build.sh 的 KEND 关卡保证镜像永不越界。 */
#define KPT_BASE  0x3D000UL     /* v1.73：内核区三张细页表（PD[32..34]），装载镜像上限 0x3D000 */
#define KERN_BASE 0x4000000UL   /* v1.71：内核链接基址挪到 64MB */

/* v1.61 KASLR：stage2 把内核镜像搬到随机物理基址 P 后写进信箱
   0x5810（dword）。0 = 没启用（老路：恒等映射）。 */
u64 vm_kaslr_base(void) {
    return *(u32 *)0x5810UL;
}

/* v1.34：用户区细页表。v1.71：26 张表搬到 0x100000（低 2MB 恒等
   大页 pd[0] 里，内核专属），用户区扩成整块 0x200000~0x3600000
   （52MB，pd[1..26]）——内核堆已让位搬去 0x3E00000（mm.c），
   brk/mmap 不再被 2MB 缺口卡腰。 */
#define UPT_BASE   0x100000UL
#define UPT_COUNT  26                        /* 用户区 52MB / 2MB = 26 张 */
#define USER_LO    0x200000UL
#define USER_HI    0x3600000UL
/* v1.89.24 [wfp] pf案探针已完成使命（pf 案 2026-12-10 定谳=ld.so 自举
 * 序列跑第二遍，判别由 [x] 探针落定），v1.89.25 摘除让位 [hb] 心跳。 */
/* 第 t 张表（0 起）管的 2MB 基址与页目录号：va>>21 - 1 = t */
static inline u64 upt_lo(int t) { return 0x200000UL + (u64)t * 0x200000UL; }
static inline int upt_pd(int t) { return t + 1; }
/* 用户页表项的通用底座：P|RW|USER|NX（默认可写禁执行）
   v1.89.7：NX_BIT/UPT_DEFAULT 定义上移 kernel.h（proc.c build_exec_cr3 共用） */
#define EFER_NXE   (1UL << 11)          /* EFER 第 11 位 = NXE 总开关（不是 63！） */
#define MSR_EFER   0xC0000080UL

/* ============================================================
 * v1.79 M5：用户区 B（内存扩容手术）
 * 老用户区 A：0x200000~0x3600000（52MB，pd[1..26]，恒等细页）。
 * KASLR 窗口：64~128MB（stage2 定死，-m 128M 的内存顶）。
 * QEMU 给到 -m 1G 时，128MB 以上到 992MB 全是空地——划成
 * 用户区 B，默认 2MB 大页（P|RW|USER|NX，恒等），细页分裂
 * 按需来（ub_pt_obtain：装载器上 W^X 锁时才领 4KB 细页表），
 * 免得 432 张表一次吃掉 1.7MB 低内存。细页表池放 0x3F000000
 * （B 区顶之上、1GB 内存顶之下，4MB 够 1024 张表）。
 * -m 128M 老配置下 vm_region_b_hi()=0，一切走老路，零回归。
 * ============================================================ */
/* UB_LO/UB_HI_MAX/UB_PTPOOL/UB_PTPOOL_N 四个宏 v1.79 起住 kernel.h
 * （kpti.c 影子同步要用同一套边界，见 kpti_sync_bregion） */

static void vm_reload_cr3(void);  /* 前置声明（定义在 user_pt_for 之后） */
static u64 cur_user_cr3(void);    /* v1.79：ub_pt_obtain 影子同步要用（定义在 CR3_MAIN 附近） */

/* QEMU fw_cfg（0x510/0x511）读 RAM 尺寸：选择器 3 = RAM 字节数（u64 LE） */
static u64 vm_ram_top(void) {
    static u64 cached;
    if (cached) return cached;
    asm volatile("outw %w0, %w1" :: "a"((u16)3), "Nd"((u16)0x510));
    u64 v = 0;
    for (int i = 0; i < 8; i++) {
        unsigned char b;
        asm volatile("inb %1, %0" : "=a"(b) : "Nd"((u16)0x511));
        v |= (u64)b << (8 * i);
    }
    cached = v;
    return v;
}

/* B 区顶：-m 1G 及以上返回 0x3E000000，否则 0（未启用） */
u64 vm_region_b_hi(void) {
    return (vm_ram_top() >= 0x40000000UL) ? UB_HI_MAX : 0;
}

static u32 ub_pool_next;   /* 已用掉的池表数 */

/* B 区按需分裂：*pde 是页目录项地址。大页（PS=1）→ 领池表、
 * 填恒等细页（默认 RW+NX）、装回；已是细页表 → 直接回表址。 */
static u64 ub_pt_obtain(u64 *pde, u64 va) {
    u64 e = *pde;
    if (!(e & 0x1)) return 0;                    /* 没挂上：B 区外或未启用 */
    if (!(e & 0x80UL))                           /* PS=0：已是细页表 */
        return e & 0x000FFFFFFFFFF000UL;
    if (ub_pool_next >= UB_PTPOOL_N) return 0;   /* 池枯：保守当不存在 */
    printf("[ub] split pd[%x] old=%x %x\n", (u32)(va >> 21),
           (u32)(e >> 32), (u32)e);
    u64 pt = UB_PTPOOL + (u64)ub_pool_next * 0x1000;
    ub_pool_next++;
    u64 base = va & ~0x1FFFFFUL;
    u64 *t = (u64 *)pt;
    for (u32 i = 0; i < 512; i++)
        t[i] = (base + (u64)i * 0x1000) | UPT_DEFAULT;
    *pde = pt | 0x007;                           /* P|RW|USER 指向细页表 */
    kpti_sync_bregion(cur_user_cr3());           /* v1.79：pd 项变了，影子页目录跟着抄 */
    vm_reload_cr3();
    printf("[ub] split pd[%x] va>%x pt=%x #%d\n", (u32)(va >> 21),
           (u32)base, (u32)pt, (u32)ub_pool_next);
    return pt;
}

/* B 区默认大页装回（vm_init 建区、vm_user_reset 拆分裂共用） */
static void ub_reset_large(void) {
    u64 ubhi = vm_region_b_hi();
    if (!ubhi) return;
    u64 *pd = (u64 *)0x3000UL;
    for (u64 i = UB_LO >> 21; i < (ubhi >> 21); i++)
        pd[i] = (i << 21) | 0x087UL | NX_BIT;    /* P|RW|USER|PS|NX 恒等 */
    ub_pool_next = 0;                            /* 分裂全拆，池账归零 */
    kpti_sync_bregion(0x1000UL);                 /* v1.79：只管主空间（vm_init 时 kpti_on=0 自动跳过） */
}

/* v1.34 修复：用户细页表按当前地址空间找。主空间（CR3=0x1000，
 * stage2 布局）的 26 张表在 0x100000~0x11A000；fork 出的子空间页表
 * 跟着子 CR3 走（见 proc.c build_child_cr3：pt1=cr3+0x3000 映射
 * 0x200000~0x400000 → 副本区 0x3700000，pt2=cr3+0x4000 映射
 * 0x400000~0x600000 → 0x3900000；0x600000 以上子进程没建映射）。
 * 以前 reset/protect 一律改主空间的表——子进程 execve 时装载器
 * 撞上继承来的只读代码页，PAGE FAULT (err 3) 停机。 */
#define CR3_MAIN 0x1000UL
#define CHILD_PT_BASE 0x3600000UL    /* 与 proc.c 保持一致 */

static u64 cur_user_cr3(void) {
    u64 cr3;
    asm volatile("mov %%cr3, %0" : "=r"(cr3));
    return cr3;
}

/* 按虚拟地址找当前地址空间的用户页表（不在用户区返回 0） */
static u64 user_pt_for(u64 va) {
    u64 cr3 = cur_user_cr3();
    if (cr3 != CR3_MAIN) {                       /* 子进程：两张表 */
        if (va >= 0x200000UL && va < 0x400000UL) return cr3 + 0x3000;
        if (va >= 0x400000UL && va < 0x600000UL) return cr3 + 0x4000;
        /* v1.71：pd[3..26] 也有细页表了（build_child_cr3 建在
         * 0x3B10000 起，恒等共享区 + 私有栈）——按子页目录现查 */
        if (va >= 0x600000UL && va < 0x3600000UL) {
            u64 pde = *(u64 *)(cr3 + 0x2000 + (va >> 21) * 8);
            return pde & 0x000FFFFFFFFFF000UL;
        }
        /* v1.79：B 区按子页目录现查 + 按需分裂（fork 抄的是父的
         * 页目录项，大页/细页都可能与父共享——M5 已知限制） */
        {
            u64 ubhi = vm_region_b_hi();
            if (ubhi && va >= UB_LO && va < ubhi)
                return ub_pt_obtain((u64 *)(cr3 + 0x2000 + (va >> 21) * 8), va);
        }
        return 0;
    }
    if (va >= USER_LO && va < USER_HI)
        return UPT_BASE + (((va >> 21) - 1) * 0x1000);
    /* v1.79：B 区按需分裂细页表 */
    {
        u64 ubhi = vm_region_b_hi();
        if (ubhi && va >= UB_LO && va < ubhi)
            return ub_pt_obtain((u64 *)0x3000UL + (va >> 21), va);
    }
    return 0;
}

static void vm_reload_cr3(void) {
    u64 cr3;
    asm volatile("mov %%cr3, %0" : "=r"(cr3));
    asm volatile("mov %0, %%cr3" :: "r"(cr3));
}

/* 页错误恢复：打印一句就跳回 shell 主循环（不返回） */
static void pf_recover(void) {
    /* v1.89.89 劫持案定谳修复：pf_recover 原假设「闯祸者=shell 自己的
     * 前台程序（主进程档案）」，换栈调 task_shell 等于把任意闯祸任务
     * 改行当 shell——r18995a [dr] 实锤 pid=45（glxtest vfork 子）经此
     * 入 desktop_run，ret=0x401b7d6 与开机路径同位；这就是五号班
     * 「glxtest 被劫持替 shell 跑桌面」的入口（[xs] 排除的 user.asm
     * 两条退出路径之外的第三处，C 侧）。修复：非主进程任务闯祸改走
     * 标准退场（变僵尸+叫醒等待链，42 的 vfork 循环见 P_ZOMBIE 放行），
     * 调度器切回 shell，主进程全程无恙。 */
    if (proc_cur() && !proc_cur_is_main()) {
        serial_puts("[pfr] pid=");
        serial_putint(proc_cur_pid());
        serial_puts(" killed, not hijacked\n");
        proc_sig_exit();             /* noreturn：非主进程走僵尸退场 */
    }
    g_exc_nest = 0;              /* v1.89.45：所有回收路径汇点，嵌套账清零防残留误报 */
    console_set_color(0x0C);
    printf("[vm] shell survived, back to prompt.\n");
    console_set_color(0x0F);
    console_putc('\n');
    shell_len = 0;
    /* v1.34 修复：先把内核栈退回被弃程序的启动点再进 shell。
       故障中断帧压在 sys_stack 顶，就地进 shell 会让新 shell 帧
       贴着栈顶——下一个程序 int 0x80 的中断帧也固定压栈顶，
       会把还活着的 shell 调用链覆盖掉（实测 run3 exit 后内核
       拿用户区字节当代码跑）。saved_rsp 之上全是可弃的旧链，
       新 shell 在它下面重新长，互不干扰。 */
    extern u64 saved_rsp;
    if (saved_rsp)
        asm volatile("mov %0, %%rsp" :: "r"(saved_rsp));
    /* v1.19 修复：异常门进来时 CPU 已自动关中断（IF=0），如果就这样
       跳回 shell，shell 一 hlt 全系统睡死（心跳、按键全停）。
       必须先 sti 把中断开回来，再回 shell。 */
    asm volatile("sti");
    task_shell();                /* noreturn：重新打印 mini> 并继续收键 */
}

/* 中断帧布局：isr.asm 的 pf_stub 压了 15 个寄存器，
   CPU 又压了 SS RSP RFLAGS CS RIP ERR（err 在最外层） */
struct pf_frame {
    u64 regs[15];                /* rax rcx rdx rsi rdi r8-r11 rbx rbp r12-r15 */
    u64 err;
    u64 rip;
    u64 cs;
    u64 rflags;
    u64 rsp;
    u64 ss;
};

/* ============================================================
 * v1.89.79 [fbuf] 非串口取证缓冲区——伪象窗内取证路线三选一之 c。
 * 78 系实证串口两类输出形态（probe_puts 字符串流/probe_putc 数字流）
 * 窗内全吞（钥匙⑯），改纯 mov 写固定物理内存 0x180000（低 2MB 恒等
 * 映射、UPT 0x10A000 之后、用户区 A 0x200000 之前空档，KASLR 窗
 * 64~128MB 之外，128M/1G 均在），风暴后宿主侧 monitor pmemsave
 * 回收——宿主直读 QEMU 进程内存，不经客户机任何读路径，读伪象
 * 无从作用。每条 32B：seq+tag+16 字节数据+和校验，环形 127 条。
 * 头部记 KASLR 基址 P（0x5810 信箱），宿主据 P 换算 fx_t_lit 物理
 * 地址后可再 pmemsave 直读真实内存值，与 fbuf 记录的客户机 CPU
 * 读值对比 = 读伪象终章判别（fbuf 脏+pmemsave 净=读路径实锤；
 * 同脏=内存真被写）。
 * ============================================================ */
#define FX_FBUF   0x180000UL
#define FBUF_MAGIC 0x31485546UL   /* "FUH1" LE */
void fbuf_put(u32 tag, const void *src, u32 n) {
    volatile u32 *hdr = (volatile u32 *)FX_FBUF;
    if (hdr[0] != FBUF_MAGIC) {
        hdr[0] = FBUF_MAGIC;
        hdr[1] = 0;
        hdr[2] = *(volatile u32 *)0x5810UL;   /* KASLR 基址 P 一次性入档 */
    }
    u32 cnt = hdr[1];
    volatile u8 *rec = (volatile u8 *)(FX_FBUF + 16 + (u64)(cnt % 127) * 32);
    const volatile u8 *s = (const volatile u8 *)src;
    u32 sum = tag * 7u + n;
    rec[0] = (u8)cnt; rec[1] = (u8)(cnt >> 8);
    rec[2] = (u8)(cnt >> 16); rec[3] = (u8)(cnt >> 24);
    rec[4] = (u8)tag;
    for (u32 i = 0; i < n && i < 16; i++) { rec[8 + i] = s[i]; sum += s[i]; }
    rec[24] = (u8)sum; rec[25] = (u8)(sum >> 8);
    rec[26] = (u8)(sum >> 16); rec[27] = (u8)(sum >> 24);
    hdr[1] = cnt + 1;   /* 计数最后写：半条记录不会被判读 */
}

/* v1.89.93 [wpf] 44 悬案写者陷阱：布防页（0=未布防）。do_mmap 对
 * len=0x1ff000 的 B 区大块把「块基址+0x21000」页设 RO，第一笔写
 * 触发 #PF 进 pf_handler 的 [wpf] 分支留痕放行。 */
u64 g_watch_page = 0;

void vm_watch_arm(u64 page) {
    u64 pt = user_pt_for(page);
    if (!pt) return;
    u64 *e = &((u64 *)pt)[(page >> 12) & 0x1FF];
    u64 phys = *e & 0x000FFFFFFFFFF000UL;
    if (!phys) return;
    *e = phys | 0x005UL;             /* P|USER，收 W（数据只读陷阱） */
    g_watch_page = page;
    vm_reload_cr3();
    serial_puts("[wpg] p="); serial_puthex64(page); serial_puts("\n");
}

/* v1.89.97 [wpd] 段风暴裁决陷阱：ld.so .dynamic 页写者陷阱（独立于
 * [wpf] 的 44 案陷阱页，两陷阱可并存）。elf_load_interp 在 [dchk]
 * 之后对 .dynamic 所在页（0x837000）布防，抓 [dchk] 之后第一个写
 * 者——r19004a 定谳「双加发生在 [dchk]（exec 时）与 RELR 循环之
 * 间、且 RELR 循环读的是双加后的内存原值」，第一个写者 RIP 即「
 * 谁先加 0x800000」的实锤。 */
u64 g_dyn_watch = 0;
int g_dyn_writes = 0;                /* v1.89.98：本轮装载写者计数（[wdg] 时清零） */

void vm_watch_arm_dyn(u64 page) {
    u64 pt = user_pt_for(page);
    if (!pt) return;
    u64 *e = &((u64 *)pt)[(page >> 12) & 0x1FF];
    u64 phys = *e & 0x000FFFFFFFFFF000UL;
    if (!phys) return;
    *e = phys | 0x005UL;             /* P|USER，收 W（数据只读陷阱） */
    g_dyn_watch = page;
    g_dyn_writes = 0;                /* v1.89.98：每次装载独立 48 发预算 */
    vm_reload_cr3();
    serial_puts("[wdg] p="); serial_puthex64(page); serial_puts("\n");
}

/* v1.89.98 段风暴修法（夜场圆桌定案）：把 [va,va+len) 覆盖的页上
 * RO 锁（P|USER，收 W 收 NX）。装载器把 .dynamic 页只读化——
 * glibc 对只读 .dynamic 走访问时加基址路径（l_ld_readonly=1），
 * 就地调整（双加根源）被跳过。若 glibc 仍尝试就地写，[wpd] 陷阱
 * 逐笔留痕、v1.89.99 单步放行不卡死，r19006a 直接裁决。 */
void vm_user_dyn_readonly(u64 va, u64 len) {
    if (!len) return;
    u64 start = va & ~0xFFFUL;
    u64 end = (va + len + 0xFFFUL) & ~0xFFFUL;
    for (u64 a = start; a < end; a += 0x1000) {
        u64 pt = user_pt_for(a);
        if (!pt) continue;
        u64 *e = &((u64 *)pt)[(a >> 12) & 0x1FF];
        u64 phys = *e & 0x000FFFFFFFFFF000UL;
        if (phys) *e = phys | 0x005UL;
    }
    vm_reload_cr3();
}

/* v1.89.99 #DB 单步重布防：[wpd] 命中时放行写（恢复 RW）并置 TF，
 * 写退役后 #DB 进这里——重新上 RO、清 TF，写者无感继续跑。
 * r19006a_1 教训：页常驻 RO 会让同一笔写永远不能退役（同写者
 * n=1..9 死循环打爆串口断路器）。db_stub 帧布局（无错误码）：
 * 0-8=rax rcx rdx rsi rdi r8-r11，9=rip 10=cs 11=rflags。 */
int g_dyn_rearm = 0;
void default_handler(u64 *sp, int has_ec);   /* 兜底在 vm.c 后段 */

void db_handler(u64 *frame) {
    if (g_dyn_rearm) {
        g_dyn_rearm = 0;
        if (g_dyn_watch) {
            u64 pt = user_pt_for(g_dyn_watch);
            if (pt) {
                u64 *e = &((u64 *)pt)[(g_dyn_watch >> 12) & 0x1FF];
                u64 phys = *e & 0x000FFFFFFFFFF000UL;
                if (phys) *e = phys | 0x005UL;   /* 重新上 RO */
            }
        }
        frame[11] &= ~0x100UL;                   /* 清 TF，单步结束 */
        vm_reload_cr3();
        return;
    }
    default_handler(frame, 0);   /* 非我方 TF：兜底验尸 */
}

/* v1.91：SMEP/SMAP 自测探针（0 点任务单）。PD[33] 临时改 U=1，
 * 内核态执行/读取应 #PF，pf_handler arm 分支恢复继续。 */
static volatile int g_pf_probe_arm;
static volatile int g_pf_probe_hit;
static volatile int g_pf_probe_mode;
static u64 g_pf_probe_ret;

#define PROBE_PAGE 0x3000000UL   /* v1.91.3：用户区 U=1 细页表页（PD[24]/UPT t=23） */

static void pf_handler_impl(u64 *sp);

static void vm_smep_smap_probe(int has_smep, int has_smap) {
    /* v1.91.3：探针页弃用内核区 PD[33] 热改——r19224 实测 invlpg 版
     * SMEP 仍不触发，int 日志首条即老签名 #PF IP=0x4507fff（垃圾执行
     * 踩栈取指越界），PD[33] 热改+TLB 路径在 QEMU TCG 下不可靠，且
     * 垃圾执行落点在内核栈区，危险。改用用户区现成 U=1 细页表页
     * 0x3000000（vm_init 开头已铺 P|RW|USER|NX）：只清该 4KB 页 PTE
     * 的 NX 位放行执行——SMEP 不触发时执行 ud2 走 #UD，6 号门兜底
     * 干净停；映射属性除 NX 外自引导即存在，TLB 变量只剩清 NX 一步。
     * 判别点：若本版 [smep] 仍 NO/无打印，则 QEMU TCG 的 SMEP 检查
     * 本身存疑，与页表热改无关。 */
    u64 *pte = (u64 *)(UPT_BASE + (((PROBE_PAGE >> 21) - 1) * 0x1000));
    u64 old_pte = *pte;
    *pte = old_pte & ~NX_BIT;       /* 探针页放行执行（清 NX） */
    asm volatile("invlpg (%0)" :: "r"(PROBE_PAGE) : "memory");
    vm_reload_cr3();
    /* SMAP 已开：内核写 U=1 页须先 stac 放行，写完 clac 收口 */
    asm volatile("stac");
    *(volatile u32 *)PROBE_PAGE = 0x0B0F0B0FUL;  /* ud2;ud2：未拦截走 #UD 不静默 */
    asm volatile("clac");
    if (has_smap) {
        /* v1.91.4：SMAP 测试提前——读 U=1 页不会 #UD 断流，无论拦截
         * 与否都能走到打印，先拿决定性判读。 */
        g_pf_probe_mode = 2;
        g_pf_probe_arm = 1; g_pf_probe_hit = 0;
        *(volatile u64 *)PROBE_PAGE;  /* 读 U=1 页：SMAP 拦→关位重执行 */
        g_pf_probe_arm = 0; g_pf_probe_mode = 0;
        {   u64 c4;
            asm volatile("mov %%cr4,%0" : "=r"(c4));
            asm volatile("mov %0,%%cr4" :: "r"(c4 | (1UL << 21)));
        }
        serial_puts("[smap] ");
        serial_puts(g_pf_probe_hit ? "OK\n" : "NO\n");
    } else {
        serial_puts("[smap] cpuid-no\n");
    }
    if (has_smep) {
        /* v1.91.4：SMEP 测试回退 r19231 已验证的 ud2+lea 1f 内联 asm——
         * 软着陆版（&&label+jmp*%0，r19237-44 四连）确定性无声死，死因
         * 未明勿再用。[smep] 标签提前到 jmp 之前：SMEP 不拦截时执行
         * ud2 走 #UD（6 号门兜底回 shell），串口见 "[smep] " 无 OK/NO
         * 即判读=执行流未归=SMEP 未拦截（r19231 已实锤 QEMU TCG 不拦）。 */
        g_pf_probe_arm = 1; g_pf_probe_hit = 0;
        serial_puts("[smep] ");
        asm volatile(
            "lea 1f(%%rip), %%rax\n\t"
            "mov %%rax, %0\n\t"
            "jmp *%1\n"
            "1:\n\t"
            : "+m"(g_pf_probe_ret)
            : "r"((u64)PROBE_PAGE)
            : "rax");
        g_pf_probe_arm = 0;
        serial_puts(g_pf_probe_hit ? "OK\n" : "NO\n");
    } else {
        serial_puts("[smep] cpuid-no\n");
    }
    /* v1.91.3：恢复 PTE 的 NX 原值——探针页永久可执行会让用户区
     * 多出一块可执行页，且 ud2 残留有踩雷风险 */
    *pte = old_pte;
    asm volatile("invlpg (%0)" :: "r"(PROBE_PAGE) : "memory");
    vm_reload_cr3();
}

void pf_handler(u64 *sp) {
    struct pf_frame *f = (struct pf_frame *)sp;
    /* v1.91：SMAP 收口——探针/验尸读用户区全程开 AC；fatal 不收口。 */
    asm volatile("stac");
    /* v1.91：probe 恢复分支——arm 期间 #PF 恢复到预存点继续。 */
    if (g_pf_probe_arm) {
        g_pf_probe_arm = 0; g_pf_probe_hit = 1;
        if (g_pf_probe_mode == 2) {      /* SMAP 探针：临时关位重执行读 */
            u64 c4;
            asm volatile("mov %%cr4,%0" : "=r"(c4));
            asm volatile("mov %0,%%cr4" :: "r"(c4 & ~(1UL << 21)));
            g_pf_probe_arm = 1;
            return;                      /* 不改 rip，重执行那条读 */
        }
        f->rip = g_pf_probe_ret;
        asm volatile("clac");
        return;
    }
    pf_handler_impl(sp);
    asm volatile("clac");
}

static void pf_handler_impl(u64 *sp) {
    struct pf_frame *f = (struct pf_frame *)sp;
    u64 cr2;
    asm volatile("mov %%cr2, %0" : "=r"(cr2));

    /* v1.89.79 [fbuf] 风暴拍 'S'：每个 #PF 进门先记 fx_t_lit 内存
     * 读值（风暴 2 波/轮全经 pf_stub，环形留最后 127 拍）。 */
    fbuf_put(0x53, fx_t_lit, 16);

    /* v1.89.97 [wpd] 段风暴裁决陷阱：ld.so .dynamic 页（0x837000）
     * 写者序列。v1.89.98 多次化：r19005a 实测一次性陷阱被开机自测的
     * ld.so 消耗（[wpd] 只拍到首写者 ld.so+0x20233），glxtest 那遍
     * 的写者序列全盲；而 [dchk] 两轮均文件原值 + [pfD] 风暴现场双加
     * 态（DT_RELR=0x1000da8）把「第二次加基址」挤在自举内部——
     * 需要整段写者序列（rip+旧值）才能定位第二遍调整者。改为每轮
     * 装载 48 发预算：命中只记 n/cr2/rip/old，页保持 RO 让写重执行，
     * 打满 48 发恢复 RW 撤防（[wpdX]），防自举写爆串口。[wpdD] 全量
     * 快照只在每轮首写打一份。 */
    if (g_dyn_watch && (f->err & 0x3) == 0x3
        && (cr2 & ~0xFFFUL) == g_dyn_watch) {
        g_dyn_writes++;
        serial_puts("[wpd] n="); serial_putint(g_dyn_writes);
        serial_puts(" cr2="); serial_puthex64(cr2);
        serial_puts(" rip="); serial_puthex64(f->rip);
        serial_puts(" old="); serial_puthex64(*(volatile u64 *)cr2);
        serial_puts("\n");
        if (g_dyn_writes == 1) {
            serial_puts("[wpdD]");
            for (int i = 0; i < 18; i++) {
                serial_putc_s(' ');
                serial_puthex64(*(volatile u64 *)(0x837e58UL + (u64)i * 16));
                serial_puts(":");
                serial_puthex64(*(volatile u64 *)(0x837e58UL + (u64)i * 16 + 8));
            }
            serial_puts("\n");
        }
        if (g_dyn_writes >= 48) {
            u64 wpt = user_pt_for(g_dyn_watch);
            if (wpt) {
                u64 *we = &((u64 *)wpt)[(g_dyn_watch >> 12) & 0x1FF];
                u64 wphys = *we & 0x000FFFFFFFFFF000UL;
                *we = wphys | 0x007UL;
            }
            g_dyn_watch = 0;
            g_dyn_rearm = 0;
            serial_puts("[wpdX] cap 48\n");
            vm_reload_cr3();
            return;                  /* 撤防，写者无感 */
        }
        /* v1.90.02 隔离变体A（摘 v1.89.99 单步重布防）：首写命中即
         * 恢复 RW 撤防（[wpdX] one-shot，回到 v1.89.97 语义）——
         * 无 TF 窗口、无 #DB 重布防。判据：若 exit 127 消失（对照
         * r19005a 同位置成功），则 127 系 v1.89.99 TF 竞态引入。 */
        {
            u64 wpt = user_pt_for(g_dyn_watch);
            if (wpt) {
                u64 *we = &((u64 *)wpt)[(g_dyn_watch >> 12) & 0x1FF];
                u64 wphys = *we & 0x000FFFFFFFFFF000UL;
                *we = wphys | 0x007UL;
            }
            g_dyn_watch = 0;
            g_dyn_rearm = 0;
            serial_puts("[wpdX] one-shot\n");
            vm_reload_cr3();
            return;                  /* 撤防，写者无感 */
        }
    }

    /* v1.89.93 [wpf] 44 悬案写者陷阱：44 等 0x15312xxx 页上的
     * 0xffffffff（r18999a/r19000a 两轮一致，页在 [mm] m=…len=1ff000
     * 块内偏移 0x21000，分配时清零、运行期被写）。do_mmap 布防把
     * 该页设 RO，第一笔写触发 #PF 到这里：留痕 task/cr2/rip/err 后
     * 解除陷阱（PTE 恢复 RW）并返回重执行写指令——写者无感，抓
     * 首个写者 RIP 定位 glibc 调用链。一次性陷阱，抓完即撤。 */
    if (g_watch_page && (f->err & 0x3) == 0x3
        && (cr2 & ~0xFFFUL) == g_watch_page) {
        u64 wpt = user_pt_for(g_watch_page);
        if (wpt) {
            u64 *we = &((u64 *)wpt)[(g_watch_page >> 12) & 0x1FF];
            u64 wphys = *we & 0x000FFFFFFFFFF000UL;
            *we = wphys | 0x007UL;
        }
        g_watch_page = 0;
        serial_puts("[wpf] t="); serial_putint(sched_cur_task());
        serial_puts(" cr2="); serial_puthex64(cr2);
        serial_puts(" rip="); serial_puthex64(f->rip);
        serial_puts(" err="); serial_puthex64(f->err);
        serial_puts("\n");
        vm_reload_cr3();
        return;                      /* 重执行这笔写 */
    }

    if ((f->err & 0x1) && (f->err & 0x2) &&          /* 写了只读页 */
        cr2 >= KERN_BASE && (u64)__ro_end > cr2) {
        sched_hold(1);
        console_set_color(0x0C);
        printf("[vm] PAGE FAULT: write to read-only kernel memory\n");
        printf("[vm]   address %x blocked, rip=%x, instruction skipped.\n", cr2, f->rip);
        console_set_color(0x0F);
        sched_hold(0);
        f->rip = (u64)pf_recover;    /* 跳过闯祸的写指令，回 shell */
        return;
    }
    /* v1.34：用户区的锁也接住——ring 3 程序写只读代码页、
       或跳进禁执行页，都算越权，拦下后回 shell（程序了断，
       系统活着）。内核态碰用户区的锁照旧停机（那是内核的锅）。
       v1.79：B 区（-m 1G 时 128MB 以上）同等对待。 */
    {
        int in_user = (cr2 >= USER_LO && cr2 < USER_HI);
        u64 ubhi = vm_region_b_hi();
        if (ubhi && cr2 >= UB_LO && cr2 < ubhi) in_user = 1;
        if ((f->err & 0x1) && in_user && (f->cs & 3)) {
        sched_hold(1);
        console_set_color(0x0C);
        if (f->err & 0x2)
            printf("[vm] BLOCKED: user program wrote to read-only page\n");
        else if (f->err & 0x10)
            printf("[vm] BLOCKED: user program jumped to non-executable page\n");
        else {
            sched_hold(0);
            goto halt;               /* 其他用户区保护错按老规矩办 */
        }
        printf("[vm]   address %x, program stopped, shell survived.\n", cr2);
        console_set_color(0x0F);
        sched_hold(0);
        pf_recover();                /* v1.34 修复：直接回 shell（noreturn）。
                                        不能设 f->rip 走 iret——cs 还是 ring 3，
                                        用户态执行内核代码会二次缺页停机。 */
        return;
        }
    }
    /* 其他页错误：报地址和错误码后停机（裸机没别的活路） */
halt:
    /* v1.89.78 [pfb] 真第二挂点：验尸前时刻拍——r18977a 批内证伪
     * 「新探针零执行」（实为读伪象改写标签、值存活），本拍抓「验尸
     * 进场前」的 fx_t_lit 状态，与验尸内 [litb]/[lit] 形成时刻对照：
     * pfb 脏+litb 净=污染窗在验尸前且已复原（单发瞬态定谳素材）；
     * pfb/litb 同脏=窗口持续。字节读带 '.' 防混（同 [litb] 格式），
     * 另附 u64 直读两拍。probe 直写不碰栈不经 serial 链。 */
    {
        volatile const unsigned char *pbp = (volatile const unsigned char *)(u64)fx_t_lit;
        volatile u64 *plp = (volatile u64 *)(u64)fx_t_lit;
        /* v1.89.79 [fbuf] 验尸前拍 'P'：与 [pfb] 串口拍同点，内存留档 */
        fbuf_put(0x50, fx_t_lit, 16);
        probe_putc('['); probe_putc('p'); probe_putc('f'); probe_putc('b');
        probe_putc(']'); probe_putc(' ');   /* v1.89.82 脉冲 "[pfb] "，废字符串读 */
        for (int i = 0; i < 16; i++) {
            unsigned v = pbp[i];
            probe_nib(v >> 4);  /* v1.89.82 现算直写，废查表读 */
            probe_nib(v & 0xF);
            probe_putc('.');
        }
        probe_putc('|');
        for (int i = 0; i < 16; i++) {
            unsigned h = (unsigned)((plp[0] >> ((15 - i) * 4)) & 0xF);
            probe_putc(h < 10 ? (char)('0' + h) : (char)('A' + (h - 10)));
        }
        probe_putc('|');
        for (int i = 0; i < 16; i++) {
            unsigned h = (unsigned)((plp[1] >> ((15 - i) * 4)) & 0xF);
            probe_putc(h < 10 ? (char)('0' + h) : (char)('A' + (h - 10)));
        }
        probe_putc('\n');
    }
    /* v1.89.55 崩场验尸：致命 #PF 停机前同步跑全套体检打 [fx] 现场，
     * 放最前——防后续打印中途串口丢线丢关键取证（盲窗归零）。 */
    /* v1.89.63 X 拍再入闸：验尸中途被炸（g_in_autopsy=1）的致命
     * #PF 不再重入验尸，直写 X+RIP+CR2 后停机——RIP 即验尸内
     * 肇事指令（r18962a r5 PD 风暴闭环的定案探针）。
     * v1.89.64 X 拍一票复位：63 系三轮 X 闸串口取证全丢，改尽力
     * 打印后 RAX=RIP/RBX=CR2 蓄意三重故障复位，定案走 int 日志
     * reset_ctx 前帧寄存器，同时终结另一核风暴（noreturn）。 */
    if (g_in_autopsy) {
        probe_xdump(f->rip, cr2);
        xgate_blow(f->rip, cr2);
    }
    proc_autopsy();
    sched_hold(1);
    console_set_color(0x0C);
    printf("[vm] PAGE FAULT at %x (err %x) - halted.\n", cr2, (u32)f->err);
    printf("[vm]   rip=%x rsp=%x tick=%x\n", f->rip, f->rsp, (u32)sys_ticks);
    /* v1.86 接手调试：倾倒故障指令字节（rip 起向前 16 字节，
       所在页刚在执行必然已映射，不会再二次缺页）。
       v1.89.22：17b 指令倾出已结案（v1.89.18 改写证伪定案，
       v1.89.21 曾删一处残留）——本块为重复残留，删除给
       [x] 判别探针腾内核 0x3D000 硬上限空间。 */
    /* v1.89.6 调试（e26h）：glxtest ld.so envp 野指针案——故障时刻
       倾倒初始栈块（linux_stack_init 落栈的那份）与 r8/r14，
       对照落栈时的回读，看块有没有被改。 */
    {
        extern u64 dbg_init_rsp;
        serial_puts("[pf] rip="); serial_puthex64(f->rip);
        /* v1.89.11 诊断（e26t 后）：补 task 号——e26t 实锤 -smp 1 也复现
           ld.so+0xa60d pf，且发生在 fork child47 之后，父/子归属未定，
           task 号是判定 pf 在父进程还是刚 fork 出的子进程的钥匙。 */
        serial_puts(" task="); serial_puthex64((u64)sched_cur_task());
        /* v1.89.10 诊断（e26q）：补 cr2/err——故障地址与错误码是
           定位用户态运行期 pf（ld.so+0xa60d 案）归属的钥匙：
           err bit0=-present bit1=写 bit4=取指，cr2 直接指认肇事页。 */
        serial_puts(" cr2="); serial_puthex64(cr2);
        serial_puts(" err="); serial_puthex64(f->err);
        /* 临时诊断（验收后撤）：全帧关键位 + 现场指令字节双读 */
        serial_puts("\n[diag2] cs="); serial_puthex64(f->cs);
        serial_puts(" rfl="); serial_puthex64(f->rflags);
        serial_puts(" rsp="); serial_puthex64(f->rsp);
        serial_puts(" ss="); serial_puthex64(f->ss);
        serial_puts("\n[diag3] @rip:");
        {   volatile const u8 *p = (volatile const u8 *)f->rip;
            for (int k = 0; k < 12; k++) {
                u8 b1 = p[k]; u8 b2 = p[k];
                serial_putc_s(' ');
                serial_putc_s("0123456789ABCDEF"[(b1 >> 4) & 0xF]);
                serial_putc_s("0123456789ABCDEF"[b2 & 0xF]);
                if (b1 != b2) { serial_putc_s('!'); }
            }
        }
        serial_puts("\n");
        /* v1.91：[pfR]/[pfD] RELR/段风暴案探针整体退役（两案均已收官
         * 翻篇，腾 R E 段页界给 SMEP/SMAP 落码；判读先例见 18:23 班
         * [urip]/[rtchk2] 退役）。 */
        /* v1.89.55：ld.so RELR 案（0x20497）专用倾倒整体退役——r8/r14/
         * r11/r12/r13、regs2 全寄存器、tbl@rcx 表倾倒、[pf]d 判别位
         * （v1.89.18 改写证伪定案、r6 现行落证后全案自洽结案），给
         * [fx] 崩场验尸腾 0x3E000 装载空间；通用 rip/task/cr2/err 行
         * 保留，寄存器细节由 [fx] 现场接棒。 */
    }
    /* v1.90.x：MOZ_CRASH 原因字符串即时报因（14:23 班令）。gMozCrashReason
       运行时地址 = libxul 真基址 0xACEC000（r19011a_1 [mm] L455 实测，
       旧注释 0xACE8000 过时）+ vaddr 0xa06f860 = 0x14D5B860，
       崩溃前已写入原因串指针；恒等映射下直接读。
       全链 serial_puts+probe_nib 现算——printf 只画帧缓冲不落串口，
       停机前串口必须可见报因（逐字节读+现算 hex，无 TCG 读伪象载体）。 */
    {
        /* v1.90.x [tls] TLS 别名探针（18:23 班）：崩时打印崩溃任务与主进程
         * 各自档案里的 FS 基址——两者相等即「TLS 未每线程独立」实锤；
         * 不等则该假说对此崩案证伪，转头查 glibc 层。 */
        struct proc *tls_cp = (struct proc *)proc_cur();
        struct proc *tls_mp = (struct proc *)proc_by_pid(42);
        /* 紧凑版：p<pid> <档案FS> m<主进程FS> l<活寄存器FS>——
         * c==m 且 pid≠42 = 别名实锤；c 对 l 错 = 切换没装载。 */
        u32 tlo, thi;
        asm volatile("rdmsr" : "=a"(tlo), "=d"(thi) : "c"(0xC0000100UL));
        serial_puts("[tls]p");
        serial_putint(proc_cur_pid());
        serial_putc_s('c');
        serial_puthex64(tls_cp ? tls_cp->fs_base : 0);
        serial_putc_s('m');
        serial_puthex64(tls_mp ? tls_mp->fs_base : 0);
        serial_putc_s('l');
        serial_puthex64(((u64)thi << 32) | tlo);
        serial_puts("\n");
        u64 rp = *(const volatile u64 *)0x14D5B860UL;
        serial_puts("[vm]mrp=");
        serial_puthex64(rp);
        serial_puts("\n");
        if (rp >= 0x1000UL && rp < 0x40000000UL) {
            /* 先查二级页表确认 rp 页已映射，再读字符串，避免内核二次缺页 */
            u64 dpe = *(u64 *)(0x3000UL + (rp >> 21) * 8);
            if (dpe & 0x1) {
                u64 ptb2 = dpe & 0x000FFFFFFFFFF000UL;
                u64 pte2 = *(u64 *)(ptb2 + ((rp >> 12) & 0x1FF) * 8);
                serial_puts("[vm]pte=");
                serial_puthex64(pte2);
                serial_puts("\n");
                if (pte2 & 0x1) {
                    const volatile u8 *s = (const volatile u8 *)rp;
                    serial_puts("[vm]md@");
                    serial_puthex64(rp);
                    serial_puts(":");
                    for (int q = 0; q < 48; q++) {
                        serial_putc_s(' ');
                        probe_nib((unsigned)s[q] >> 4);
                        probe_nib((unsigned)s[q] & 0xF);
                    }
                    serial_puts("\n");
                    /* 按 std::string 理解：首 8 字节若是指针再倾倒一层 */
                    u64 dp2 = *(const volatile u64 *)rp;
                    if (dp2 >= 0x1000UL && dp2 < 0x40000000UL) {
                        u64 dpe3 = *(u64 *)(0x3000UL + (dp2 >> 21) * 8);
                        if (dpe3 & 0x1) {
                            u64 ptb3 = dpe3 & 0x000FFFFFFFFFF000UL;
                            u64 pte3 = *(u64 *)(ptb3 + ((dp2 >> 12) & 0x1FF) * 8);
                            if (pte3 & 0x1) {
                                const volatile u8 *t = (const volatile u8 *)dp2;
                                serial_puts("[vm]mi@");
                                serial_puthex64(dp2);
                                serial_puts(":");
                                for (int q = 0; q < 48; q++) {
                                    serial_putc_s(' ');
                                    probe_nib((unsigned)t[q] >> 4);
                                    probe_nib((unsigned)t[q] & 0xF);
                                }
                                serial_puts("\n");
                            }
                        }
                    }
                }
            }
        }
    }
    /* v1.79 M5 调试：倾倒 cr2 的两级页表，定位 B 区丢页 */
    {
        u64 cr3v;
        asm volatile("mov %%cr3, %0" : "=r"(cr3v));
        printf("[vm]   cr3=%x\n", (u32)cr3v);
        u64 dpde = *(u64 *)(0x3000UL + (cr2 >> 21) * 8);
        printf("[vm]   pd[%x]=%x %x\n", (u32)(cr2 >> 21),
               (u32)(dpde >> 32), (u32)dpde);
        if (dpde & 0x1) {
            u64 ptb = dpde & 0x000FFFFFFFFFF000UL;
            u64 dpte = *(u64 *)(ptb + ((cr2 >> 12) & 0x1FF) * 8);
            printf("[vm]   pte=%x %x (pt@%x)\n", (u32)(dpte >> 32),
                   (u32)dpte, (u32)ptb);
            /* 倾倒细表 0x50~0x60 项 */
            for (int q = 0x50; q <= 0x58; q++) {
                u64 qe = *(u64 *)(ptb + q * 8);
                printf("[vm]   pte[%x]=%x %x\n", q, (u32)(qe >> 32), (u32)qe);
            }
        }
    }
    console_set_color(0x0F);
    /* v1.89.29 修复（pf 路径 hold_sched 泄漏案）：致命停机前清本核封锁账。
     * 实锤：v1.89.28 对账批 r1 pf 后 [sv] i=0/3/4 h=2——halt 路径
     * sched_hold(1) 一笔 + shell 包命令的 hold(1) 一笔，两笔账无人消，
     * core 0 从此禁止换人，runnable 任务全饿死（[sv] 5s 告警坐实）。
     * 同时死循环 cli;hlt 改 sti;hlt：cli 连时钟中断一起屏蔽，即使
     * hold 清了调度器 tick 也进不来，照样不换人；sti 后核保持活着，
     * 停机任务被切走后系统继续跑（压测里 pf 轮后还能接着判读）。 */
    sched_hold_release();
    for (;;) asm volatile("sti; hlt");
}

/* v1.89.45 [nest] 异常嵌套抓捕账本：isr.asm 两个兜底桩入口计数，
 * ≥2 = 桩内再异常（r0061 判读⑤的风暴第一现场），isr.asm 调
 * exc_nest_dump 倾倒首帧后蓄意三重故障。default_handler 正常兜底
 * 回 shell 前清零。 */
u8 g_exc_nest = 0;
void exc_nest_dump(u64 *sp, int has_ec) {
    /* 调用点在 15 连 push 之前：sp 直指 CPU 帧。
     * 带 ec 帧：sp[0]=ec sp[1]=RIP sp[2]=CS sp[3]=RFLAGS sp[4]=RSP sp[5]=SS；
     * 无 ec 帧：整体前移一槽（RIP 在 sp[0]）。 */
    if (has_ec) {
        serial_puts("[nest] d="); serial_putint(g_exc_nest);
        serial_puts(" ec="); serial_puthex64(sp[0]);
        serial_puts(" rip="); serial_puthex64(sp[1]);
        serial_puts(" cs="); serial_puthex64(sp[2]);
        serial_puts(" rfl="); serial_puthex64(sp[3]);
        serial_puts(" rsp="); serial_puthex64(sp[4]);
        serial_puts(" ss="); serial_puthex64(sp[5]);
        serial_puts("\n");
    } else {
        serial_puts("[nest] d="); serial_putint(g_exc_nest);
        serial_puts(" noec rip="); serial_puthex64(sp[0]);
        serial_puts(" cs="); serial_puthex64(sp[1]);
        serial_puts(" rfl="); serial_puthex64(sp[2]);
        serial_puts(" rsp="); serial_puthex64(sp[3]);
        serial_puts(" ss="); serial_puthex64(sp[4]);
        serial_puts("\n");
    }
    /* v1.89.55 崩场验尸：嵌套风暴蓄意三重故障前，reset 前同步跑
     * 全套体检并打 [fx] 现场，把盲窗归零（定时哨兵对「写完立刻崩」
     * 的写手天然失明，崩场时刻是最后的取证机会）。 */
    /* v1.89.63 X 拍再入闸（同 halt 路径）：cr2 不可得记 0。
     * v1.89.64 X 拍一票复位：停机改蓄意三重故障复位（同 halt 路径）。 */
    if (g_in_autopsy) {
        probe_xdump(has_ec ? sp[1] : sp[0], 0);
        xgate_blow(has_ec ? sp[1] : sp[0], 0);
    }
    proc_autopsy();
}

/* v1.13：兜底异常处理（0~31 号，#PF 除外）。
   用户程序踩到不支持的指令（如 #UD）时接住，报 RIP 回 shell，
   不再让无门的异常连锁成三重重启。 */
void default_handler(u64 *sp, int has_ec) {
    /* v1.14 修正：带错误码的异常（#GP 等）CPU 多压一个错误码，
       RIP 在 sp[16]；以前一律读 sp[15]，#GP 时打的是错误码不是
       RIP——「at 2038」假象的一半来源。 */
    u64 rip = has_ec ? sp[16] : sp[15];
    sched_hold(1);
    console_set_color(0x0C);
    if (has_ec)
        printf("[cpu] exception in user program: err=%x rip=%x - stopped.\n",
               sp[15], rip);
    else
        printf("[cpu] exception in user program at %x - stopped.\n", rip);
    printf("[cpu] back to shell.\n");
    console_set_color(0x0F);
    sched_hold(0);
    g_exc_nest = 0;              /* v1.89.45：正常兜底不累积嵌套账 */
    pf_recover();                /* noreturn */
}

/* 把内核区（PD[8..10]）换成 4KB 细页并给内核上锁 */
void vm_init(void) {
    u64 *pd = (u64 *)0x3000UL;       /* stage2 建的页目录 */

    /* v1.34：先拧开 EFER.NXE——NX 位不开这个开关就是保留位，
       页表里写了它 CPU 直接报错。必须在任何带 NX 的页表项
       生效前打开。 */
    u64 efer = rdmsr(MSR_EFER);
    wrmsr(MSR_EFER, efer | EFER_NXE);

    /* v1.34：用户区 2MB 大页全部换成 4KB 细页（每页可单独管权限）。
       默认 P|RW|USER|NX：可写、禁执行——栈和堆天生就该这样，
       代码段的执行权等装载器按 ELF 段属性再发。
       v1.71：26 张表铺满 0x200000~0x3600000。 */
    for (int t = 0; t < UPT_COUNT; t++) {
        u64 *upt = (u64 *)(UPT_BASE + (u64)t * 0x1000);
        for (u32 i = 0; i < 512; i++)
            upt[i] = (upt_lo(t) + (u64)i * 0x1000) | UPT_DEFAULT;
        /* 页目录项换成细页表：P|RW|USER（去掉 PS 大页位） */
        pd[upt_pd(t)] = (u64)upt | 0x007;
    }

    /* v1.89.7：exec arena 恒等窗口（PD[35..63]，supervisor-only）。
     * 内核要在 exec-split 子空间摸 arena（页表/栈副本/scratch），
     * 主空间页目录也得有这段恒等映射，两边才看得到同一份物理。
     * 坑（e26j 实测）：必须带 PS 位（0x083=2MB 大页）——写成
     * 0x003 会被 CPU 当「页表指针」去走，指向的却是 arena 数据，
     * 内核自己一摸 0x4600000 就缺页死循环。 */
    for (int i = 35; i < 64; i++)
        pd[i] = ((u64)i * 0x200000UL) | 0x083;

    /* v1.79 M5：B 区建区（-m 1G 起用，-m 128M 空转） */
    ub_reset_large();

    /* v1.13：开 CR4.OSFXSR（不开则 SSE 报 #UD）。
       v1.91（0 点任务单）：补 SMEP/SMAP——Z-OS 对比唯一未落码里程碑。
       CPUID leaf7 先查（QEMU -cpu core2duo,+smep,+smap），独立置位；
       内核区 U=0 故 SMEP 不伤内核执行；SMAP 由 syscall/pf_handler
       的 stac 收口。 */
    /* v1.91.1 时序修复：pf 门必须先于探针安装——原在 vm_init 末尾
     * （探针之后），probe 触发的 #PF 落到通用兜底桩被吃掉，探针
     * 恢复点永远走不到（成功批缺 [smep]/[smap] 的根因，r182231
     * 128M 批速败同因）。pf 桩为普通门（ist=0），无 TSS/IST 依赖，
     * 提前安装安全。 */
    extern char pf_stub;
    idt_set_gate(14, &pf_stub);

    u32 eax7, ebx7, ecx7, edx7;
    eax7 = 7; ecx7 = 0;
    asm volatile("cpuid" : "+a"(eax7), "=b"(ebx7), "+c"(ecx7), "=d"(edx7));
    /* v1.91 修正：CPUID leaf7 EBX 位号——SMEP=bit7，SMAP=bit20。
       原稿误读 bit20/bit21（bit21 实为 AVX512_IFMA），单开 +smap
       时误判有 SMEP，写 CR4 触发 #GP 三重故障无声重启。 */
    int has_smep = (int)((ebx7 >> 7) & 1UL);
    int has_smap = (int)((ebx7 >> 20) & 1UL);
    u64 cr4;
    asm volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1UL << 9);
    if (has_smep) cr4 |= (1UL << 20);
    if (has_smap) cr4 |= (1UL << 21);
    asm volatile("mov %0, %%cr4" :: "r"(cr4));
    /* 临时诊断（验收后撤）：CR4 与 CPUID leaf7 EBX 落串口 */
    {   u64 c4d; asm volatile("mov %%cr4,%0" : "=r"(c4d));
        serial_puts("[diag] ebx7="); serial_putint((int)ebx7);
        serial_puts(" cr4hi="); serial_putint((int)(c4d >> 32));
        serial_puts(" cr4lo="); serial_putint((int)c4d);
        serial_puts("\n");
    }
    vm_smep_smap_probe(has_smep, has_smap);

    /* v1.67：内核区三张细页表（PD[8..10]，stage2 已建好并挂上）。
     * KASLR 未启用时（老路）重建恒等映射。 */
    for (int t = 0; t < 3; t++) {
        u64 *kpt = (u64 *)(KPT_BASE + (u64)t * 0x1000);
        if (vm_kaslr_base() == 0)
            for (u32 i = 0; i < 512; i++)
                kpt[i] = (KERN_BASE + (u64)t * 0x200000 + (u64)i * 0x1000) | 0x003;
    }

    /* 内核代码 + 只读数据：收走写权限（跨三张 PT 索引） */
    for (u64 a = KERN_BASE; a < (u64)__ro_end; a += 4096) {
        u64 idx = (a - KERN_BASE) >> 12;
        u64 *kpt = (u64 *)(KPT_BASE + (idx >> 9) * 0x1000);
        kpt[idx & 0x1FF] &= ~0x2ULL;
    }

    /* v1.1：第二个 2MB（0x200000~0x400000）划给用户态。
       加上 USER 位，ring 3 才有资格访问——用户程序和它的栈都在这。
       坑：x86 的权限检查是四级页表逐级「与」——PML4、PDPT、PD
       任何一级没给 USER 位，整条路都算内核专属。所以上层两级
       也要补上（它们只是放行，真正的门禁还在最末级的 PDE 上）。
       v1.34：pd[1..26] 已在上面换成细页表（自带 USER 位），这里
       不再动它们。 */
    *(u64 *)0x1000UL |= 0x4;         /* PML4[0] */
    *(u64 *)0x2000UL |= 0x4;         /* PDPT[0] */

    /* v1.2：网卡 MMIO 的「路」等 PCI 扫描拿到真实地址再修
       （见 vm_map_device，net_init 里调用）。
       坑：0x5000 是 stage2 存 8x8 字库的地方（清了它屏幕就全白），
       挑 0x6000 这页真空闲的放新页目录。 */
    u64 *pdpt = (u64 *)0x2000UL;
    u64 *net_pd = (u64 *)0x6000UL;
    for (u32 i = 0; i < 512; i++) net_pd[i] = 0;
    pdpt[3] = 0x6000UL | 0x003;      /* 第 4 个 1GB 段（0xC0000000+）挂上新页目录 */

    /* 改完页表必须刷 TLB：CPU 会缓存查表结果，不刷就用旧账 */
    u64 cr3;
    asm volatile("mov %%cr3, %0" : "=r"(cr3));
    asm volatile("mov %0, %%cr3" :: "r"(cr3));

    /* 关键开关：CR0.WP。不开它，内核态（ring 0）写只读页是
       静默放行的，#PF 根本不触发——锁了也白锁 */
    u64 cr0;
    asm volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 |= (1UL << 16);              /* WP = Write Protect */
    asm volatile("mov %0, %%cr0" :: "r"(cr0));

    /* 挂页错误门（14 号异常）：v1.91.1 已提前到探针之前 */
}

/* v1.2：把设备 MMIO 所在的 2MB 映进内核地址空间（P|RW，2MB 大页）。
   PCI 扫描拿到网卡 BAR 真实地址后调用，CPU 才摸得到寄存器。 */
void vm_map_device(u64 phys) {
    u64 base = phys & ~0x1FFFFFULL;              /* 对齐到 2MB */
    u64 *net_pd = (u64 *)0x6000UL;
    net_pd[(base - 0xC0000000UL) / 0x200000UL] = base | 0x83;  /* P|RW|PS(2MB) */
    u64 cr3;
    asm volatile("mov %%cr3, %0" : "=r"(cr3));
    asm volatile("mov %0, %%cr3" :: "r"(cr3));   /* 刷 TLB */
}

/* ============================================================
 * v1.34 — 用户区 W^X 上锁/解锁
 * ============================================================ */

/* 全部解锁回默认：P|RW|USER|NX（可写禁执行）。
   换程序前必须调——上一个程序留下的只读代码页会让装载器
   写不进新字节（CR0.WP 对内核也生效）。 */
void vm_user_reset(void) {
    u64 cr3 = cur_user_cr3();
    if (cr3 != CR3_MAIN) {           /* 子进程：表在子 CR3，物理是副本区 */
        u64 *upt[2] = { (u64 *)(cr3 + 0x3000), (u64 *)(cr3 + 0x4000) };
        u64 upt_lo2[2] = { 0x3700000UL, 0x3900000UL };
        for (int t = 0; t < 2; t++)
            for (u32 i = 0; i < 512; i++)
                upt[t][i] = (upt_lo2[t] + (u64)i * 0x1000) | UPT_DEFAULT;
        /* v1.89.7：pd[3..25] 不再强制恒等——exec-split 子的表在
         * exec arena，物理页是自己的 scratch/栈副本，重置成恒等
         * 会把子内存写回父进程（e26i 根因）。保留原物理页，只把
         * 权限位解锁回默认。pd[26]（子私有栈副本区）同理不动。 */
        for (int t = 2; t < 25; t++) {
            u64 pt = user_pt_for(upt_lo(t));
            if (!pt) continue;
            u64 *e = (u64 *)pt;
            for (u32 i = 0; i < 512; i++) {
                u64 phys = e[i] & 0x000FFFFFFFFFF000UL;
                if (phys) e[i] = phys | UPT_DEFAULT;
            }
        }
    } else {
        /* v1.71：26 张表全量重置（主空间整块用户区） */
        for (int t = 0; t < UPT_COUNT; t++) {
            u64 *upt = (u64 *)(UPT_BASE + (u64)t * 0x1000);
            for (u32 i = 0; i < 512; i++)
                upt[i] = (upt_lo(t) + (u64)i * 0x1000) | UPT_DEFAULT;
        }
        /* v1.79：B 区拆回 2MB 大页默认（丢弃全部细页分裂，池账归零） */
        ub_reset_large();
    }
    vm_reload_cr3();
}

/* 区间版解锁：只动 [va, va+len) 的页。
   动态程序先装主程序再装 ld.so——全局 reset 会把主程序刚上好
   的 W^X 锁一起抹掉（执行权没了，跳进入口就停机）。 */
void vm_user_reset_range(u64 va, u64 len) {
    u64 start = va & ~0xFFFUL;
    u64 end = (va + len + 0xFFFUL) & ~0xFFFUL;
    for (u64 a = start; a < end; a += 0x1000) {
        u64 pt = user_pt_for(a);
        if (!pt) continue;
        u64 *e = &((u64 *)pt)[(a >> 12) & 0x1FF];
        u64 phys = *e & 0x000FFFFFFFFFF000UL;
        *e = phys | UPT_DEFAULT;
    }
    vm_reload_cr3();
}

/* v1.89.8：用户区安全清零——只清当前地址空间里【实际映射】的页。
 * arena 版 exec-split 子（build_exec_cr3）的 pd[16..25] 与 pd[26]
 * 下段故意不映射（scratch 只盖 0x600000~0x2000000），装载器
 * v1.19 的全用户区盲写清零在 0x2000000 处内核态 #PF 停机
 * （e26j/e26k 冻结根因：rip 卡 elf_load_disk_sl 清区循环，
 * and qword [rax],0 @ rax=0x2000000）。主空间与 fork 子全映射，
 * 行为与盲写一致；未映射页本来就没有旧数据可清，跳过即对。 */
void vm_user_zero_present(u64 lo, u64 hi) {
    for (u64 a = lo & ~0xFFFUL; a < hi; a += 0x1000) {
        /* v1.89.44 [zp] 清零进度探针：每 1MB 一行——r0060 四轮全死在
         * 本循环内（[elfsl] t3 zeroing 后无 zeroed），粗定位死点页区间。 */
        if ((a & 0xFFFFFUL) == 0) {
            serial_puts("[zp] a="); serial_puthex64(a);
            serial_puts(" t="); serial_putint(sched_cur_task());
            serial_puts("\n");
        }
        u64 pt = user_pt_for(a);
        if (!pt) continue;
        u64 *e = &((u64 *)pt)[(a >> 12) & 0x1FF];
        u64 phys = *e & 0x000FFFFFFFFFF000UL;
        if (!phys) continue;   /* 未映射：跳过 */
        /* v1.89.34 [zo] 清零产权审计：用户区页的物理必须落在用户区
         * 本体（恒等）或 memfd 池（0x7B00000~0x7F00000，fork 继承的
         * 共享映射合法在册）。指到内核堆(0x3E00000+)/内核镜像即页表
         * 被踩或陈旧映射——倾倒现场并拒绝落写，把三重故障变成留痕跳过。 */
        /* v1.89.40：子空间合法物理白名单收敛——fork 副本区
         * （build_child_cr3：0x200000~0x400000→0x3700000、
         * 0x400000~0x600000→0x3900000）与 exec arena
         * （build_exec_cr3：EXEC_ARENA_BASE=0x4600000，scratch
         * 0x600000~0x2000000 的物理页领自 arena，窗口至 0x8000000）
         * 都是在册合法目标。r2238 批 t=3 十二连 [zo]=副本区误报；
         * r0033 批（副本区放行后）露出被 12 条上限盖住的 arena 族
         * （0x600000→0x4630000）——两族都是探针设计缺口，非腐败。
         * 主空间仍只认恒等+memfd 池。 */
        int zo_child = (cur_user_cr3() != CR3_MAIN);
        /* v1.89.45 收紧：主空间恒等区从「phys < 0x3600000」改为
         * 「phys == a」——旧口径下用户 PTE 若被踩/陈旧指到内核镜像
         * 物理页（0x400000~0x406xxxx 同在 0x3600000 内），清零会静默
         * 糊掉内核且审计不报。恒等区本义就是 VA=phys，按本义验。
         * r0061 判读⑦a 方向：exec 清零窗口动内核侧账本的嫌疑口之一。 */
        int zo_ok = phys == a ||
            (phys >= 0x7B00000UL && phys < 0x7F00000UL) ||
            (zo_child && phys >= 0x3700000UL && phys < 0x3B00000UL) ||
            (zo_child && phys >= 0x4600000UL && phys < 0x8000000UL);
        if (!zo_ok) {
            static u8 zo_n;
            if (zo_n < 12) {
                zo_n++;
                serial_puts("[zo] a="); serial_puthex64(a);
                serial_puts(" pte="); serial_puthex64(*e);
                serial_puts(" t="); serial_putint(sched_cur_task());
                serial_puts("\n");
            }
            continue;          /* 防御：不写 */
        }
        u64 *v = (u64 *)a;
        for (u32 k = 0; k < 512; k++) v[k] = 0;
    }
}

/* 给 [va, va+len) 上锁：x=1 发执行权（收写权限），w=1 发写权限
 * （收执行权）。两个都给或段边界跨页的页，按宽松处理（可写可
 * 执行）——宁可少锁一页，不能把程序锁死。装载器按 ELF 段调，
 * 段属性：PF_X=执行 PF_W=写。 */
void vm_user_protect(u64 va, u64 len, int x, int w) {
    if (len == 0) return;
    u64 start = va & ~0xFFFUL;
    u64 end = (va + len + 0xFFFUL) & ~0xFFFUL;
    for (u64 a = start; a < end; a += 0x1000) {
        u64 pt = user_pt_for(a);
        if (!pt) continue;
        u64 *e = &((u64 *)pt)[(a >> 12) & 0x1FF];   /* v1.34 修复：4KB 索引只取低 9 位 */
        int inside = (a >= va) && (a + 0x1000 <= va + len);
        u64 phys = *e & 0x000FFFFFFFFFF000UL;
        if (inside && x && !w)          /* 纯代码页：只读可执行 */
            *e = phys | 0x005UL;        /* P|USER，收 RW 收 NX */
        else if (inside && !x && w)     /* 纯数据页：可写禁执行 */
            *e = phys | 0x007UL | NX_BIT;
        else                            /* 边界页/两样都要：宽松放行 */
            *e = phys | 0x007UL;        /* P|RW|USER 可写可执行 */
    }
    vm_reload_cr3();
}

/* ---- v1.75：用户页重映射到指定物理页（memfd 共享映射）----
 * do_mmap 先按常规领一段用户 VA 并清零，这里把这段 VA 的 PTE
 * 逐页改指到 phys 起的物理页（P|RW|USER）——fd 读写和 mmap
 * 读写从此看到同一份字节，memfd 的共享语义就靠它。 */
void vm_user_remap_phys(u64 va, u64 len, u64 phys) {
    if (len == 0 || !phys) return;
    u64 start = va & ~0xFFFUL;
    u64 end = (va + len + 0xFFFUL) & ~0xFFFUL;
    for (u64 a = start; a < end; a += 0x1000) {
        u64 pt = user_pt_for(a);
        if (!pt) return;                 /* 用户区外：静默放弃（调用方保证对齐） */
        u64 *e = &((u64 *)pt)[(a >> 12) & 0x1FF];
        *e = (phys + (a - start)) | 0x007UL;   /* P|RW|USER */
    }
    vm_reload_cr3();
}
