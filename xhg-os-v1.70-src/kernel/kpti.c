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
 * 影子页表放在 UPT（0x604000 止）与堆（0x610000 起）之间的
 *   空档 0x605000~0x608000；子进程影子放 0xC05000（pd[6] 大页
 *   里，子页表只用到 +0x5000）。v1.67：内核挪到 0x1000000 后，
 *   影子直接共享内核区三张 supervisor-only 细页表，白名单退休。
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

/* v1.67：白名单 KPT 退休。内核挪到 0x1000000（PD[8..10] 三张
 * supervisor-only 细页表，stage2 建好），影子直接共享这三张表——
 * ring3 照样摸不到（U/S=0），GDT/IDT/TSS/栈/入口桩全在内核镜像里，
 * 一张不漏。低 2MB 用恒等大页（信箱/VGA/字体，supervisor-only）。 */
#define SBASE_MAIN  0x605000UL   /* 主空间影子：PML4/PDPT/PD 三页 */
#define SBASE_CHILD 0xC05000UL   /* 子空间影子：PML4/PDPT/PD 三页 */

/* 给一个地址空间建影子 CR3。
 * kern_cr3 布局（主/子同构）：PML4=cr3、PDPT=cr3+0x1000、PD=cr3+0x2000。
 * 影子只抄用户区 PD 项（1/2/4/5 号：程序、副本区、mmap——共享细页表，
 * 内核改映射影子自动跟着变）；内核区（8/9/10 号）共享 stage2 的
 * supervisor-only 细页表；堆（3 号）、子页表区（6 号）不给。
 * v1.67 补课：PDPT[3]（0xC0000000+）要共享主空间的 net_pd（0x6000）——
 * LAPIC（0xFEE00000）、IOAPIC（0xFEC00000）也在这一段，中断随时打在
 * 影子 CR3 上（EOI、smp_cur_core 读 LAPIC ID），不映射就 #PF 三重
 * 故障（实测 linuxpt 一跑就重启）。net_pd 叶子项全是 supervisor-only
 * 大页（base|0x83，无 USER 位），ring3 摸不到；中间层 supervisor-only
 * 对内核专属页安全（USER 位要求只针对用户区）。共享整页后，
 * vm_map_device 后续改动影子自动跟着变。 */
u64 kpti_build_shadow(u64 kern_cr3) {
    u64 base = (kern_cr3 == 0x1000UL) ? SBASE_MAIN : SBASE_CHILD;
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
    sPD[8]    = 0x3A000UL | 0x003;         /* 内核 0x1000000~0x1200000 */
    sPD[9]    = 0x3B000UL | 0x003;         /* 内核 0x1200000~0x1400000 */
    sPD[10]   = 0x3C000UL | 0x003;         /* 内核 0x1400000~0x1600000 */
    sPD[1]    = srcPD[1];                  /* 用户 0x200000~0x400000 */
    sPD[2]    = srcPD[2];                  /* 用户 0x400000~0x600000 */
    sPD[4]    = srcPD[4];                  /* mmap/副本 0x800000~0xA00000 */
    sPD[5]    = srcPD[5];                  /* mmap 0xA00000~0xC00000 */
    sPDPT[3]  = 0x6000UL | 0x003;          /* 共享 net_pd：LAPIC/IOAPIC/网卡 MMIO */
    return base;
}

u64 kpti_shadow_main(void) {
    return SBASE_MAIN;
}

void kpti_init(void) {
    kpti_build_shadow(0x1000UL); /* 主空间影子（vm_init 之后调用，用户 PD 项已就位） */
    kpti_kcr3 = 0x1000UL;
    kpti_ucr3 = SBASE_MAIN;      /* 开机默认主空间；调度器随后接管 */
    kpti_on = 1;
}
