/* ============================================================
 * XHG OS v1.60 — KPTI 内核页表隔离（Kernel Page Table Isolation）
 * 思路（对齐 Z-OS v1.5/v1.6 的功课，参考 Linux pti 实现）：
 *   每个地址空间发两张页表——
 *     内核 CR3：全量映射（原 cr3，内核态专用）；
 *     用户影子 CR3：只映射用户区 + 进内核必需的几页
 *       （GDT/IDT/TSS/中断栈/入口桩代码/切换锚点）。
 *   ring3 永远跑在影子 CR3 上，内核内存从用户视图里整个消失；
 *   进内核第一条指令就换回内核 CR3，出内核回 ring3 前换回影子。
 *   Meltdown 式的侧信道读用户态再也够不到内核堆、文件缓存和
 *   绝大部分内核正文。
 * 页粒度妥协（与真 Linux 的 trampoline 独立段相比）：入口桩
 *   所在的 user.o/isr.o 正文页必须在影子里可见，否则 CPU 进不
 *   来。这几页是 supervisor-only（U/S=0），ring3 直接访问照样
 *   #PF，只是挡不住 Meltdown 式投机读——真要焊死得把入口桩
 *   挪进独立链接段，留给 v1.6x。
 * 影子页表：v1.67 起内核挪进独立细页表，影子直接共享内核区
 *   supervisor-only 细页表，白名单退休。主空间影子 v1.71 放
 *   0x3FF0000（内核堆区顶，pd[31] 大页，supervisor 专属）；
 *   子进程页表搬去 0x3600000（pd[27] 大页），子影子放 0x3605000
 *   （子页表只用到 +0x5000）。
 * 切换锚点 kpti_kcr3/kpti_ucr3/kpti_scratch 由调度器维护：
 *   kpti_kcr3 = 当前地址空间的内核 CR3（进内核换它）
 *   kpti_ucr3 = 当前地址空间的影子 CR3（回用户换它）
 *   kpti_scratch = 进内核换表前借存 rax（rax 是系统调用号，
 *     不能砸；本页在影子里有映射，换表前可写）
 * ============================================================ */
#include "kernel.h"

/* user.asm / isr.asm 引用的切换锚点（进内核桩换表前要摸） */
u64 kpti_kcr3 = 0x1000UL;    /* 开机默认 = 主内核 CR3，kpti_init 后生效 */
u64 kpti_ucr3 = 0;           /* 0 = 尚未启用（进内核桩先判空跳过） */
u64 kpti_scratch = 0;

u64 kpti_on = 0;             /* C 侧可读的启用开关（自检/调试用） */

/* v1.67：白名单 KPT 退休。内核挪到 0x4000000（v1.71，PD[32..34]
 * 三张 supervisor-only 细页表，stage2 建好），影子直接共享这三张表——
 * ring3 照样摸不到（U/S=0），GDT/IDT/TSS/栈/入口桩全在内核镜像里，
 * 一张不漏。低 2MB 用恒等大页（信箱/VGA/字体，supervisor-only）。 */
#define SBASE_MAIN  0x3FF0000UL     /* v1.71：主空间影子（内核堆区顶，pd[31]
                                       supervisor 专属——0x605000 旧址已划进
                                       用户区，程序 brk 长过来会踩影子） */
#define SBASE_CHILD 0x3605000UL    /* v1.71：子空间影子（跟子页表住 pd[27]） */

/* 给一个地址空间建影子 CR3。
 * kern_cr3 布局（主/子同构）：PML4=cr3、PDPT=cr3+0x1000、PD=cr3+0x2000。
 * 影子只抄用户区 PD 项（1..26 号：整块用户区——共享细页表，
 * 内核改映射影子自动跟着变）；内核区（32/33/34 号）共享 stage2 的
 * supervisor-only 细页表；堆（31 号）、子页表区（27 号）不给。
 * v1.67 补课：PDPT[3]（0xC0000000+）要共享主空间的 net_pd（0x6000）——
 * LAPIC（0xFEE00000）、IOAPIC（0xFEC00000）也在这一段，中断随时打在
 * 影子 CR3 上（EOI、smp_cur_core 读 LAPIC ID），不映射就 #PF 三重
 * 故障（实测 linuxpt 一跑就重启）。net_pd 叶子项全是 supervisor-only
 * 大页（base|0x83，无 USER 位），ring3 摸不到；中间层 supervisor-only
 * 对内核专属页安全（USER 位要求只针对用户区）。共享整页后，
 * vm_map_device 后续改动影子自动跟着变。 */
u64 kpti_build_shadow(u64 kern_cr3) {
    /* v1.89.7：影子基址参数化——exec arena 子的 cr3 不定值，
     * 影子一律放 cr3+0x5000（fork 子 0x3600000 时结果=SBASE_CHILD 不变） */
    u64 base = (kern_cr3 == 0x1000UL) ? SBASE_MAIN : kern_cr3 + 0x5000;
    u64 *sPML4 = (u64 *)base, *sPDPT = (u64 *)(base + 0x1000);
    u64 *sPD   = (u64 *)(base + 0x2000);
    u64 *srcPD = (u64 *)(kern_cr3 + 0x2000);

    for (int i = 0; i < 512; i++) {
        sPML4[i] = 0; sPDPT[i] = 0; sPD[i] = 0;
    }
    /* v1.60 补课（12-05）：中间层必须带 USER 位——x86 页表 walk 取
     * 各层最严权限，PML4/PDPT 层 supervisor-only 会让 ring3 对整个
     * 512GB 的访问全部 #PF（实测 linux2 进用户态第一条取指就
     * err=0x15）。ring3 的保护靠内核区 PT 的页级 U/S 兜住，
     * 中间层放开不影响隔离效果。 */
    sPML4[0]  = (base + 0x1000) | 0x007;   /* P|RW|US */
    sPDPT[0]  = (base + 0x2000) | 0x007;   /* P|RW|US */
    sPD[0]    = 0x83UL;                    /* 低 2MB 恒等大页（信箱/VGA/字体） */
    sPD[32]   = 0x42000UL | 0x003;         /* v1.89.58：PT 区再上挪，给内核装载镜像让路 */
    sPD[33]   = 0x43000UL | 0x003;         /* 内核 0x4200000~0x4400000 */
    sPD[34]   = 0x44000UL | 0x003;         /* 内核 0x4400000~0x4600000 */
    for (int i = 1; i <= 26; i++)          /* v1.71：整块用户区 pd[1..26] */
        sPD[i] = srcPD[i];
    /* v1.79 M5：B 区（0x8000000+，pd[0x40..]）也归用户区——不抄的话
     * ring3 跑在影子 CR3 上访问 B 区全部 #PF non-present（err=6，
     * 实测 linux6 动态 glibc 写 0x82056C8 必炸）。B 区细页表池物理
     * 共享，pd 项装好后叶子改动影子自动可见；这里只抄 pd 项。 */
    {
        u64 ubhi = vm_region_b_hi();
        for (u64 i = UB_LO >> 21; ubhi && i < (ubhi >> 21); i++)
            sPD[i] = srcPD[i];
    }
    sPDPT[3]  = 0x6000UL | 0x003;          /* 共享 net_pd：LAPIC/IOAPIC/网卡 MMIO */
    /* v1.89.7：exec arena 恒等窗口（PD[35..63]，supervisor-only）——
     * 内核大部分时间跑在影子 CR3 上，pf_handler 倾倒页表、内核摸
     * arena 都要这段；影子没有它，故障一进 arena 区间就二次 #PF
     * 死循环（e26j 实测 rip 卡 pf_handler+0x3b5）。 */
    for (int i = 35; i < 64; i++)
        sPD[i] = ((u64)i * 0x200000UL) | 0x083;
    return base;
}

/* v1.79：B 区 pd 项变化（ub_pt_obtain 分裂 / ub_reset_large 重置）
 * 之后把主页目录的 B 区段重抄进影子页目录。叶子 pte 在池表里
 * 物理共享不用管；只有 pd 项（大页↔细页表切换）影子看不见。 */
void kpti_sync_bregion(u64 kern_cr3) {
    if (!kpti_on) return;                  /* vm_init 先于 kpti_init，开机建区时跳过 */
    u64 ubhi = vm_region_b_hi();
    if (!ubhi) return;                     /* -m 128M 老配置：没有 B 区 */
    u64 base = (kern_cr3 == 0x1000UL) ? SBASE_MAIN : kern_cr3 + 0x5000;  /* v1.89.7 参数化 */
    u64 *sPD   = (u64 *)(base + 0x2000);
    u64 *srcPD = (u64 *)(kern_cr3 + 0x2000);
    for (u64 i = UB_LO >> 21; i < (ubhi >> 21); i++)
        sPD[i] = srcPD[i];
}

u64 kpti_shadow_main(void) {
    return SBASE_MAIN;
}

/* v1.91.5 晨场班诊断：四级 walk 打印（定位 enter_user 取指 RSVD 污染层）。
 * VA==PA 恒等可达：主影子在 pd[31] 大页、子影子在 arena 恒等窗口。 */
void kpti_walk_dump(u64 cr3, u64 va, const char *tag) {
    u64 pml4e = ((u64 *)(cr3 & ~0xFFFUL))[(va >> 39) & 0x1FF];
    u64 pdpt  = pml4e & 0x000FFFFFFFFFF000UL;
    u64 pdpte = pdpt ? ((u64 *)pdpt)[(va >> 30) & 0x1FF] : 0;
    u64 pd    = pdpte & 0x000FFFFFFFFFF000UL;
    u64 pde   = pd ? ((u64 *)pd)[(va >> 21) & 0x1FF] : 0;
    serial_puts("[wk] "); serial_puts(tag);
    serial_puts(" cr3=");  serial_puthex64(cr3);
    serial_puts(" pml4e="); serial_puthex64(pml4e);
    serial_puts(" pdpte="); serial_puthex64(pdpte);
    serial_puts(" pde=");   serial_puthex64(pde);
    if (pde & 0x80) { serial_puts(" PS1\n"); return; }
    u64 pt  = pde & 0x000FFFFFFFFFF000UL;
    u64 pte = pt ? ((u64 *)pt)[(va >> 12) & 0x1FF] : 0;
    serial_puts(" pte=");   serial_puthex64(pte);
    serial_puts("\n");
}

void kpti_init(void) {
    kpti_build_shadow(0x1000UL); /* 主空间影子（vm_init 之后调用，用户 PD 项已就位） */
    kpti_kcr3 = 0x1000UL;
    kpti_ucr3 = SBASE_MAIN;      /* 开机默认主空间；调度器随后接管 */
    kpti_on = 1;
    kpti_walk_dump(SBASE_MAIN, 0x4021000UL, "boot"); /* v1.91.5 基线 */
}
