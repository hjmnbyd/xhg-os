/* ============================================================
 * MiniOS v0.4 — 中断描述符表 IDT + 8259 PIC 重映射
 * 256 个门，每个 16 字节；目前只真正挂上 IRQ1（键盘）。
 * ============================================================ */
#include "kernel.h"

struct idt_entry {
    u16 off_lo;     /* 处理函数地址低 16 位 */
    u16 sel;        /* 代码段选择子 0x08 */
    u8  ist;        /* 64 位中断栈表，不用 */
    u8  flags;      /* 0x8E = P|DPL0|中断门 */
    u16 off_mid;
    u32 off_hi;
    u32 zero;
} __attribute__((packed));

static struct idt_entry idt[256] __attribute__((aligned(16)));

/* isr.asm 里的中断包装器 */
extern char kb_stub;
extern char mouse_stub;
extern char timer_stub;
extern char ap_timer_stub;   /* v1.62 SMP：AP 本地定时器桩 */

static void set_gate(int n, void *handler) {
    u64 h = (u64)handler;
    idt[n].off_lo  = (u16)(h & 0xFFFF);
    idt[n].sel     = 0x18;   /* 64 位代码段（stage2 GDT 第 4 项），0x08 是 32 位过渡段 */
    idt[n].ist     = 0;
    idt[n].flags   = 0x8E;
    idt[n].off_mid = (u16)((h >> 16) & 0xFFFF);
    idt[n].off_hi  = (u32)(h >> 32);
    idt[n].zero    = 0;
}

/* v1.0：给 vm.c 等模块挂异常门用 */
void idt_set_gate(int n, void *handler) { set_gate(n, handler); }

/* v1.89.57：带 IST 的门——#DF 专用。IST 让硬件强制换到 TSS.ist[n-1]
   的完好栈，内核栈坏掉时异常桩才有机会跑到验尸。 */
void idt_set_gate_ist(int n, void *handler, u8 ist) {
    set_gate(n, handler);
    idt[n].ist = ist;
}

/* v1.1：DPL=3 的门——用户态程序 int 0x80 进内核走这里 */
void idt_set_gate_user(int n, void *handler) {
    set_gate(n, handler);
    idt[n].flags = 0xEE;             /* P | DPL3 | 中断门 */
}

/* v1.62 SMP：AP 复位后 IDTR 是空的，进 C 世界第一件事装同一张 IDT
   （不装的话 AP 一收定时器中断就 #GP→#DF 三重故障） */
void idt_ap_load(void) {
    struct { u16 limit; u64 base; } __attribute__((packed)) idtr = {
        sizeof(idt) - 1, (u64)idt };
    asm volatile("lidt %0" : : "m"(idtr));
}

/* v1.89.60 [idt] 哨兵取址口：r18959a 判读 boot1 死因新增「IDT 被
   打坏」实锤（CPU0 timer 服务中野跳 0x4005000=stub 表基址取指
   #PF→#UD）。IDT 运行期无合法写点（idt_set_gate 全在 init 期），
   校验和值变即野写现行。 */
u64 idt_probe_sum(void) {
    const volatile u8 *p = (const volatile u8 *)idt;
    u64 s = 0x9E3779B97F4A7C15ULL;
    for (int i = 0; i < (int)sizeof(idt); i++) s = s * 31 + p[i];
    return s;
}

void idt_init(void) {
    for (int i = 0; i < 256; i++) set_gate(i, 0);
    /* v1.13：0~31 号 CPU 异常先全挂兜底桩（#PF 稍后由 vm_init 覆盖，
       int 0x80 由 kernel.c 覆盖）——以前全指向 0，用户程序一踩
       非法指令就三重重启。 */
    extern char default_stub;
    extern char default_stub_ec;
    for (int i = 0; i < 32; i++) set_gate(i, &default_stub);
    /* v1.14：带错误码的异常换专用桩，RIP 才不会错位读成错误码 */
    int ec_vecs[] = {8, 10, 11, 12, 13, 17, 21};   /* #DF #TS #NP #SS #GP #AC #CP */
    for (unsigned i = 0; i < sizeof(ec_vecs) / sizeof(ec_vecs[0]); i++)
        set_gate(ec_vecs[i], &default_stub_ec);
    /* v1.89.57：#DF 换专桩+IST1——r18956a 实证 PF→DF 链 g_exc_nest=1
       验尸被 jbe 跳过、坏栈族连桩都进不去；df_stub 无条件验尸 */
    extern char df_stub;
    idt_set_gate_ist(8, &df_stub, 1);
    /* v1.89.99：向量 1 #DB 换专桩（DPL3）——[wpd] 单步重布防，
     * 写退役后重新上 RO；非布防期 #DB 走 default_handler 兜底 */
    extern char db_stub;
    idt_set_gate_user(1, &db_stub);
    set_gate(32, &timer_stub);       /* 0x20 = IRQ0 计时器 */
    set_gate(33, &kb_stub);          /* 0x20 + 1 = IRQ1 键盘 */
    set_gate(44, &mouse_stub);       /* 0x2C = IRQ12 鼠标（v1.7） */
    set_gate(0x50, &ap_timer_stub);  /* v1.62 SMP：AP 本地定时器 */

    struct { u16 limit; u64 base; } __attribute__((packed)) idtr = {
        sizeof(idt) - 1, (u64)idt
    };
    asm volatile("lidt %0" :: "m"(idtr));
}

/* 把 PIC 的 IRQ0-7 从 0x8-0xF 挪到 0x20-0x27，避开 CPU 异常 */
void pic_remap(void) {
    outb(0x20, 0x11); outb(0xA0, 0x11);   /* 初始化主/从片 */
    outb(0x21, 0x20); outb(0xA1, 0x28);   /* 起始向量号 */
    outb(0x21, 0x04); outb(0xA1, 0x02);   /* 级联接线 */
    outb(0x21, 0x01); outb(0xA1, 0x01);   /* 8086 模式 */
    outb(0x21, 0xFC); outb(0xA1, 0xEF);   /* 放行 IRQ0/1 键盘和 IRQ12 鼠标 */
}

/* PIT 8253/8254：让 IRQ0 每 10ms 来一次（100Hz） */
void timer_init(void) {
    u32 div = 1193182 / 100;
    outb(0x43, 0x36);                     /* 通道 0，模式 3 */
    outb(0x40, (u8)(div & 0xFF));
    outb(0x40, (u8)((div >> 8) & 0xFF));
}

/* v1.60 — KPTI 白名单取址口：影子页表要把 IDT 页放进白名单 */
u64 kpti_idt_addr(void) { return (u64)idt; }
