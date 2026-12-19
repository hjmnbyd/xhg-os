/* ============================================================
 * MiniOS v1.1 — 全新 GDT：用户段 + TSS
 * stage2 的 GDT 只有内核段。要降级到 ring 3，需要：
 *   1. DPL=3 的用户代码段/数据段（选择子 0x20/0x28）
 *   2. 一张 TSS——用户态发生中断/系统调用时，CPU 靠它找到
 *      内核栈（rsp0），不然中断直接压到用户栈上就乱套了。
 * 这里在内核里重建整张 GDT 并 lgdt 换上（内核段原样保留，
 * 选择子 0x08/0x10/0x18 不变，老代码无感）。
 * ============================================================ */
#include "kernel.h"

struct tss {
    u32 reserved0;
    u64 rsp0;          /* ring 3 → ring 0 时用的内核栈 */
    u64 rsp1, rsp2;
    u64 reserved1;
    u64 ist[7];
    u64 reserved2;
    u16 reserved3;
    u16 iopb;
} __attribute__((packed));   /* 坑：不 packed 的话 rsp0 会被对齐到
    偏移 8，而硬件固定从偏移 4 读 rsp0——读出来是 0，
    中断一切内核栈就炸（实测：int 0x80 直接 #GP） */

static u64 gdt[14];                /* 13 项（双 TSS 各占两项）+ 对齐 */
/* v1.89.58：每核一份 TSS——r18957a r5 崩轮 int 日志实锤：#DF 门挂 IST1
   后，送达要读「当前 CPU」TR 指向的 TSS.ist[0]；AP 只 lgdt 不 ltr
   （TR=0），AP 上一旦 #DF，IST 换栈读 TSS 即 #GP→三重故障
   （check_exception old:0x8 new:0xd，v=08 后零后续行）。
   v1.89.57 崩率恶化（55 批 1/6→57 批 4/6）正由此起：以前 #DF 走
   普通栈送达还能进兜底桩，挂 IST 后在 AP 上直接秒死。
   AP 改用独立 TSS+独立 IST1 栈，gdt_ap_load 配 ltr 0x60。 */
static struct tss tss;
static struct tss tss_ap;          /* v1.89.58：AP 专用 TSS（选择子 0x60） */
static u64 sys_stack[1024];        /* 系统调用/中断内核栈：8KB */
static u64 sys_stack_ap[1024];     /* v1.89.58：AP 独立 rsp0 栈（AP 理论上不进 ring3，防患） */
/* v1.89.57：IST1 专用崩场栈（4KB）。r18956a 实证：CPL=0 异常不切栈，
   内核栈一坏（SP=堆底/用户区），#DF 门压栈即二次 #PF，验尸桩永远
   得不到控制权。#DF 门挂 IST 后硬件强制换到这份完好栈，df_stub
   无条件跑 proc_autopsy——坏栈族首现即可抓全套现场。
   v1.89.58：BSP/AP 各一份，双核同时 #DF 不互相踩。 */
static u64 ist1_stack[512] __attribute__((aligned(16)));
static u64 ist1_stack_ap[512] __attribute__((aligned(16)));

/* user.asm：lgdt + 重装段寄存器 + ltr */
extern void gdt_reload(void *gdtr);
/* user.asm：v1.89.37 AP 专用——lgdt + 重装段寄存器，不 ltr（TSS 已 busy） */
extern void gdt_ap_reload(void *gdtr);
/* user.asm：v1.89.58 AP 专用——lgdt + 重装段寄存器 + ltr 0x60（AP 自己的 TSS） */
extern void gdt_ap_reload_tr(void *gdtr);

void gdt_user_init(void) {
    gdt[0] = 0;
    gdt[1] = 0x00CF9A000000FFFFULL;   /* 0x08 32 位过渡代码（原样） */
    gdt[2] = 0x00CF92000000FFFFULL;   /* 0x10 数据段（原样） */
    gdt[3] = 0x00AF9A000000FFFFULL;   /* 0x18 64 位内核代码（原样） */
    gdt[4] = 0x00A0FA000000FFFFULL;   /* 0x20 用户32位代码占位（Linux 同位） */
    gdt[5] = 0x00CFF2000000FFFFULL;   /* 0x28 用户数据：DPL=3 */
    gdt[6] = 0x00A0FA000000FFFFULL;   /* 0x30 用户代码：L=1, DPL=3 */

    /* v1.14：段布局改成 Linux 同款。sysret 的硬件约定是
       CS = STAR[63:48]+16、SS = STAR[63:48]+8（都强制 RPL3）——
       用户数据必须在用户代码下面紧挨着。STAR 高 16 位写 0x20 后，
       sysret 给出 CS=0x33、SS=0x2B，与真 Linux 用户态完全一致。
       （v1.14 之前用户代码在 0x20、数据在 0x28，顺序反了，
       sysret 只能装出 0x33/0x203B 这类野选择子，时钟中断
       iretq 一校验就 #GP——「开机 10 秒内跑 linux2 必崩」的根因。） */

    /* TSS 描述符占 16 字节（0x40 起两项）：base = &tss，type 0x89 */
    u64 base = (u64)&tss;
    u64 lim  = sizeof(tss) - 1;
    gdt[8] = (lim & 0xFFFF)
           | ((base & 0xFFFFFF) << 16)
           | (0x89ULL << 40)
           | (((lim >> 16) & 0xF) << 48)
           | (((base >> 24) & 0xFF) << 56);
    gdt[9] = base >> 32;

    /* v1.89.58：AP 专用 TSS 描述符（0x60 起两项，type 0x89 available）。
       BSP ltr 0x40 后 0x40 描述符置 busy，AP 再 ltr 它 = #GP（v1.89.36
       秒崩根因）；AP ltr 自己的 0x60（available）合法。 */
    u64 base2 = (u64)&tss_ap;
    gdt[12] = (lim & 0xFFFF)
            | ((base2 & 0xFFFFFF) << 16)
            | (0x89ULL << 40)
            | (((lim >> 16) & 0xF) << 48)
            | (((base2 >> 24) & 0xFF) << 56);
    gdt[13] = base2 >> 32;

    /* v1.12：syscall 指令专用段对。硬件约定 SS = CS + 8，而内核
       现有的代码(0x18)/数据(0x10)不相邻——syscall 一进来 SS 就会
       落在用户代码段上（实测 #GP，错误码正是 STAR 的内核部分）。
       在表尾加一对相邻段：0x50 内核代码、0x58 内核数据。 */
    gdt[10] = 0x00AF9A000000FFFFULL;  /* 0x50 64 位内核代码（同 0x18） */
    gdt[11] = 0x00CF92000000FFFFULL;  /* 0x58 内核数据（同 0x10） */

    tss.rsp0 = (u64)(sys_stack + 1024);   /* 栈从顶往下长 */
    tss.ist[0] = (u64)(ist1_stack + 512); /* v1.89.57：IST1 栈顶，#DF 门专用 */
    /* v1.89.58：AP TSS 独立栈——rsp0 防患（AP 不进 ring3），
       ist[0] 独立崩场栈，双核同时 #DF 不互踩。 */
    tss_ap.rsp0 = (u64)(sys_stack_ap + 1024);
    tss_ap.ist[0] = (u64)(ist1_stack_ap + 512);
    gdt_canary_init();                    /* v1.89.60：ist1 栈底金丝雀落印 */

    struct { u16 limit; u64 base; } __attribute__((packed)) gdtr = {
        sizeof(gdt) - 1, (u64)gdt
    };
    gdt_reload(&gdtr);
}

/* ============================================================
 * v1.89.35 — AP 上岗装内核 GDT+TSS。
 * 蹦床自带的 4 项小 GDT（0x7070，只有 0x10/0x18）只够蹦床本身
 * 用；smp_ap_main 原来只装 IDT 就开中断，AP 从此永远拿着蹦床
 * GDT（GDTR=0x7070/0x1f）+TR=0 跑内核线程——任何 >0x1f 的选择子
 * 在 AP 上都是 #GP 地雷：0x40 TSS、0x50/0x58 syscall 对、0x33/0x2b
 * 用户对全踩不了。r1423 批 r1/r6 崩溃现场（GDTR=0x7070、TR=0）与
 * r2 崩溃帧 CS=0x50/SS=0x58 即此结构性缺口的两类暴露面。
 * 装上与 BSP 同一张内核 GDT 后 AP/BSP 对称，选择子全通。
 * v1.89.58 — AP 改 ltr 自己的 TSS（0x60，available）。旧「TR=0
 * 无碍」结论死于 r18957a r5 崩轮：#DF 门挂 IST1 后，送达必须读
 * TR→TSS.ist[0]，TR=0 时读 TSS 即 #GP→三重故障（int 日志
 * check_exception old:0x8 new:0xd 实锤，v=08 后零后续行）。
 * 0x40 已被 BSP ltr 成 busy，AP ltr 0x40 = #GP（v1.89.36 教训），
 * 所以给 AP 单开 0x60 描述符 + 独立 TSS/IST1 栈。
 * ============================================================ */
void gdt_ap_load(void) {
    struct { u16 limit; u64 base; } __attribute__((packed)) gdtr = {
        sizeof(gdt) - 1, (u64)gdt
    };
    /* v1.89.58：lgdt + 重装段寄存器 + ltr 0x60（AP 自己的 TSS） */
    gdt_ap_reload_tr(&gdtr);
}

/* ============================================================
 * v1.60 — KPTI 白名单取址口：kpti.c 建影子页表时要把 GDT/TSS/
 * 中断栈这几页放进用户影子的白名单。三者都是本文件 static，
 * 外部只借地址、不碰内容。
 * ============================================================ */
u64 kpti_gdt_addr(void)   { return (u64)gdt; }
u64 kpti_tss_addr(void)   { return (u64)&tss; }
u64 kpti_stack_addr(void) { return (u64)sys_stack; }

/* ============================================================
 * v1.89.60 — [tss]/[isc] 送达链哨兵：r18959a r5 送达级死循环
 * （df_stub 第一条指令未及取指即 #GP 套 #GP，1220 万异常风暴）
 * 头号嫌疑=野写打坏 TSS.ist1（#DF 送达压栈即 #GP→升级 #DF→
 * QEMU 层重试死循环）。64 位模式硬件对 TSS 只读不写，运行期
 * 任何值变=野写现行。ist1 栈底（深端 8 槽）金丝雀抓 #DF 深溢
 * ——正常送达只压几帧，碰不到深端。
 * ============================================================ */
void gdt_canary_init(void) {
    const u64 m = 0xA5A55A5AA5A55A5AULL;
    for (int i = 0; i < 8; i++) {
        ist1_stack[i]    = m;
        ist1_stack_ap[i] = m;
    }
}

u64 tss_probe_sum(int which) {
    const volatile u8 *p = (const volatile u8 *)(which ? (const void *)&tss_ap
                                                       : (const void *)&tss);
    u64 s = 0x0123456789ABCDEFULL;
    for (int i = 0; i < (int)sizeof(struct tss); i++) s = s * 31 + p[i];
    return s;
}

u64 ist_canary_bad(void) {
    const u64 m = 0xA5A55A5AA5A55A5AULL;
    for (int i = 0; i < 8; i++) if (ist1_stack[i] != m)    return 0x100 | (u64)i;
    for (int i = 0; i < 8; i++) if (ist1_stack_ap[i] != m) return 0x200 | (u64)i;
    return 0;
}

/* ============================================================
 * v1.89.61 — 风暴内哨兵：r18960a r2/r3 判读——送达级无限风暴
 * （#PF→#DF 循环 500 万+轮不 Triple）中 tick 哨兵被盲：双核困死
 * 循环后 tick 不再被服务，[tss]/[idt]/[isc] 零报告既不定罪也不
 * 洗冤。改在 #DF 送达路径内直接比对：基线 kmain 在 idt_init 后
 * 落一次（gdt_sentinel_boot），每轮 #DF 直写 s=在岗，值变直写
 * I=IDT / J=TSS0 / K=TSS1 / L=金丝雀。纯观察。
 * ============================================================ */
static u64 g_sent_t0, g_sent_t1, g_sent_idt, g_sent_isc;
static u8  g_sent_ready;
void gdt_sentinel_boot(void) {
    g_sent_t0  = tss_probe_sum(0);
    g_sent_t1  = tss_probe_sum(1);
    g_sent_idt = idt_probe_sum();
    g_sent_isc = ist_canary_bad();
    g_sent_ready = 1;
}
void storm_sentinel(void) {
    if (!g_sent_ready) return;
    probe_putc('s');
    u64 v;
    v = idt_probe_sum();
    if (v != g_sent_idt)  { g_sent_idt  = v; probe_putc('I'); }
    v = tss_probe_sum(0);
    if (v != g_sent_t0)   { g_sent_t0   = v; probe_putc('J'); }
    v = tss_probe_sum(1);
    if (v != g_sent_t1)   { g_sent_t1   = v; probe_putc('K'); }
    v = ist_canary_bad();
    if (v != g_sent_isc)  { g_sent_isc  = v; probe_putc('L'); }
}
