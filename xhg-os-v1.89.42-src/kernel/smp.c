/* ============================================================
 * v1.63 — SMP 第二步：IOAPIC 路由 + 每核调度
 * ============================================================
 * v1.62 铺好了多核地基（AP 上线只数心跳），本版让两颗核真正
 * 各干各的：
 *   1. IOAPIC 路由——MADT 里找 IOAPIC 条目（MMIO 0xFEC00000），
 *      把 PIT（GSI 2）、键盘（GSI 1）、鼠标（GSI 12）三根老 IRQ
 *      改接到 IOAPIC，直送 BSP 的 LAPIC；8259 全屏蔽退役。
 *      中断应答也从「写 8259」换成「写 LAPIC EOI」。
 *   2. 每核调度——任务表加归属核字段：shell 和用户进程归 BSP，
 *      heartbeat 归 AP。两颗核各自的定时器（BSP=PIT 0x20 经
 *      IOAPIC，AP=LAPIC 本地定时器 0x50）各进各的调度器，
 *      只在自家任务里轮转，互不抢任务。
 *   3. 并发卫生——跨核打印加闸（同一时刻一个核画屏，同核可
 *      重入）；net_poll 的单核「牌子」升级成原子自旋锁。
 * ============================================================ */
#include "kernel.h"

/* ---- LAPIC 寄存器偏移（MMIO，默认基址 0xFEE00000） ---- */
#define LAPIC_BASE      0xFEE00000UL
#define LAPIC_ID        0x020   /* 自己的 LAPIC ID（高 24 位） */
#define LAPIC_EOI       0x0B0   /* 写 0 = 中断处理完毕 */
#define LAPIC_SPURIOUS  0x0F0   /* bit8 = APIC 全局使能 */
#define LAPIC_ICR_LO    0x300   /* 中断命令寄存器（发 IPI 用） */
#define LAPIC_ICR_HI    0x310
#define LAPIC_TIMER_LVT 0x320   /* 定时器向量表：bit17 周期模式，bit16 屏蔽 */
#define LAPIC_TIMER_ICR 0x380   /* 初始计数（写=装表，倒计数） */
#define LAPIC_TIMER_CCR 0x390   /* 当前计数（只读） */
#define LAPIC_TIMER_DCR 0x3E0   /* 分频：0xB = ÷16 */

/* ---- IOAPIC（MADT 里找，QEMU 固定 0xFEC00000） ---- */
#define IOAPIC_REGSEL   0x00    /* 选寄存器 */
#define IOAPIC_IOWIN    0x10    /* 读写窗口 */
#define IOAPIC_REDIR(n) (0x10 + (n) * 2)   /* 重定向条目 n 的低 32 位寄存器号 */

#define AP_TRAMP_ADDR   0x7000UL
#define AP_STACK_TOP    0x9F000UL
#define AP_TIMER_VEC    0x50    /* AP 本地定时器中断号（0x20=时钟 0x21=键盘已占） */

static volatile u32 *lapic;             /* MMIO 虚拟地址（=物理，恒等映射） */
static volatile u32 *ioapic;            /* v1.63：IOAPIC MMIO，0 = 没找到 */
static u32 lapic_ticks_10ms;            /* 校准结果：每 10ms 倒计数多少 */
static u32 ap_ids[8];                   /* MADT 里各 AP 的 LAPIC ID */
static u32 cpu_count = 1;               /* MADT 数出来的总核数 */
volatile u32 ap_online = 0;             /* 已上线的 AP 数（isr/本文件都摸） */
volatile u32 ap_ticks = 0;              /* AP 本地定时器心跳计数 */
                                        /* sched_ready 定义在 sched.c，AP 调度器的开工闸 */
static int ioapic_mode = 0;             /* v1.63：中断走 IOAPIC（8259 已退役） */

static inline u32 lapic_read(u32 reg) { return lapic[reg / 4]; }
static inline void lapic_write(u32 reg, u32 v) { lapic[reg / 4] = v; }

static const u8 *find_madt(void);       /* 在文件后段，ioapic_init 先用 */

/* ---- v1.63：当前核是谁（0=BSP，1+=AP）。打印闸和每核切换封锁
   都靠它分清自己人；LAPIC 还没映射时（开机极早期）当 BSP。 ---- */
int smp_cur_core(void) {
    if (!lapic) return 0;
    u32 id = lapic_read(LAPIC_ID) >> 24;
    for (u32 i = 0; i < cpu_count && i < 8; i++)
        if (ap_ids[i] == id) return (int)i;
    return 0;
}

/* ---- v1.63：中断应答统一口——IOAPIC 模式写 LAPIC EOI，
   老模式照旧喂 8259 主片。键鼠和时钟都从这走。 ---- */
void irq_eoi(void) {
    if (ioapic_mode) {
        lapic_write(LAPIC_EOI, 0);
    } else {
        outb(0x20, 0x20);
    }
}

/* ---- v1.63：IOAPIC 寄存器读写（选号 → 窗口） ---- */
static void ioapic_write(u32 reg, u32 v) {
    ioapic[IOAPIC_REGSEL / 4] = reg;
    ioapic[IOAPIC_IOWIN / 4] = v;
}
static u32 ioapic_read(u32 reg) {
    ioapic[IOAPIC_REGSEL / 4] = reg;
    return ioapic[IOAPIC_IOWIN / 4];
}

/* 把一根 GSI 接到指定向量，直送 BSP（物理目标 = BSP 的 LAPIC ID）。
   条目低 32 位：向量 | 固定投递 | 物理目标 | 边沿触发 | 不屏蔽；
   高 32 位：目标 LAPIC ID 放 bit24-27。 */
static void ioapic_route(u32 gsi, u8 vector, u32 dest_id) {
    ioapic_write(IOAPIC_REDIR(gsi), (u32)vector);
    ioapic_write(IOAPIC_REDIR(gsi) + 1, dest_id << 24);
}

/* MADT 里顺路找 IOAPIC 条目（type 1，12 字节）：
   [off+3]=ID，[off+4]=MMIO 地址，[off+8]=GSI 基准 */
static void ioapic_init(void) {
    const u8 *m = find_madt();
    if (!m) return;
    u32 len = *(const u32 *)(m + 4);
    u32 base = 0, gsi_base = 0;
    for (u32 off = 44; off < len; ) {
        u8 type = m[off], sz = m[off + 1];
        if (type == 1 && sz >= 12) {    /* IOAPIC 条目 */
            base = *(const u32 *)(m + off + 4);
            gsi_base = *(const u32 *)(m + off + 8);
            break;
        }
        if (sz == 0) break;
        off += sz;
    }
    if (!base) return;                  /* 没表不硬来，继续走 8259 老路 */
    vm_map_device(base);
    ioapic = (volatile u32 *)base;
    u32 ver = ioapic_read(0x01);        /* 版本寄存器：MMIO 通了才算数 */
    if (!ver) return;

    u32 dest = lapic_read(LAPIC_ID) >> 24;      /* 都送 BSP */
    /* ISA 老三样：PIT 在 GSI 2（不是 0！IRQ0 被接到 2 号脚），
       键盘 GSI 1，鼠标 GSI 12——向量沿用 8259 时代的号，桩不用改 */
    ioapic_route(gsi_base + 2, 0x20, dest);
    ioapic_route(gsi_base + 1, 0x21, dest);
    ioapic_route(gsi_base + 12, 0x2C, dest);

    outb(0x21, 0xFF);                   /* 8259 主从片全屏蔽，光荣退役 */
    outb(0xA1, 0xFF);
    ioapic_mode = 1;
    printf("IOAPIC: ver %x at %x, PIT/kbd/mouse routed, 8259 retired\n",
           ver & 0xFF, base);
}

static void mem_copy(void *d, const void *s, u32 n) {
    u8 *dd = d; const u8 *ss = s;
    while (n--) *dd++ = *ss++;
}

/* ---- PIT 通道 0 当秒表：中断没开也能读（锁存后读计数） ---- */
static u16 pit_read(void) {
    outb(0x43, 0x00);                   /* 锁存通道 0 */
    u16 v = inb(0x40);
    v |= (u16)inb(0x40) << 8;
    return v;
}
/* 等一个 PIT 周期（10ms）：下行计数回卷（now > last）就是过了 */
static void pit_delay_10ms(void) {
    u16 last = pit_read();
    for (;;) {
        u16 now = pit_read();
        if (now > last) return;
        last = now;
    }
}

/* ---- ACPI：RSDP → RSDT → MADT，数核 + 拿 AP 的 LAPIC ID ---- */
static int sig_eq(const u8 *p, const char *s) {
    for (int i = 0; i < 4; i++)
        if (p[i] != (u8)s[i]) return 0;
    return 1;
}
static int rsdp_ok(const u8 *r) {
    if (r[0] != 'R' || r[1] != 'S' || r[2] != 'D' || r[3] != ' ' ||
        r[4] != 'P' || r[5] != 'T' || r[6] != 'R' || r[7] != ' ')
        return 0;
    u8 sum = 0;
    for (int i = 0; i < 20; i++) sum += r[i];
    return sum == 0;
}
static const u8 *find_rsdp(void) {
    /* RSDP 签名 "RSD PTR "（8 字节）+ 前 20 字节校验和为 0。
       两段找：0xE0000~0xFFFFF 和 EBDA 0x9FC00~0x9FFFF。
       （v1.62 首版把两段塞进一个 for，条件 0xE0000<=0x9FC00 恒假，
       GCC -Os 直接折叠成"找不到"——已修，拆成两段各扫各的） */
    for (u32 p = 0xE0000; p < 0x100000; p += 16)
        if (rsdp_ok((const u8 *)p)) return (const u8 *)p;
    for (u32 p = 0x9FC00; p < 0xA0000; p += 16)
        if (rsdp_ok((const u8 *)p)) return (const u8 *)p;
    return 0;
}
static const u8 *find_madt(void) {
    const u8 *rsdp = find_rsdp();
    if (!rsdp) return 0;
    u32 rsdt_phys = *(const u32 *)(rsdp + 16);
    const u8 *rsdt = (const u8 *)rsdt_phys;
    if (!sig_eq(rsdt, "RSDT")) return 0;
    u32 len = *(const u32 *)(rsdt + 4);
    for (u32 off = 36; off + 4 <= len; off += 4) {
        const u8 *t = (const u8 *)(*(const u32 *)(rsdt + off));
        if (sig_eq(t, "APIC")) return t;
    }
    return 0;
}
static void madt_scan(void) {
    const u8 *m = find_madt();
    if (!m) return;                     /* 没表就当单核，不硬来 */
    u32 len = *(const u32 *)(m + 4);
    cpu_count = 0;
    /* 表体前 8 字节 = 32 位 LAPIC 物理地址 + 32 位全局标志，
       LAPIC 条目从 36+8=44 开始（v1.62 首版从 36 读，撞上地址低
       字节 0x00 直接 break，永远数出 1 核——已修） */
    for (u32 off = 44; off < len; ) {
        u8 type = m[off], sz = m[off + 1];
        if (type == 0 && sz >= 8) {     /* LAPIC 条目 */
            u32 flags = *(const u32 *)(m + off + 4);
            if (flags & 1) {            /* bit0 = enabled */
                if (cpu_count < 8) ap_ids[cpu_count] = m[off + 3];
                cpu_count++;
            }
        }
        if (sz == 0) break;             /* 表坏了，防死循环 */
        off += sz;
    }
    if (cpu_count == 0) cpu_count = 1;
}

/* ---- LAPIC 本地定时器校准：PIT 当秒表，量 20ms ---- */
static u32 lapic_calibrate(void) {
    lapic_write(LAPIC_TIMER_LVT, 1 << 16);      /* 屏蔽 + one-shot */
    lapic_write(LAPIC_TIMER_DCR, 0xB);          /* ÷16 */
    lapic_write(LAPIC_TIMER_ICR, 0xFFFFFFFF);
    pit_delay_10ms();
    pit_delay_10ms();
    u32 elapsed = 0xFFFFFFFF - lapic_read(LAPIC_TIMER_CCR);
    lapic_write(LAPIC_TIMER_ICR, 0);            /* 停表 */
    return elapsed / 2;                         /* 每 10ms 的计数 */
}

/* ---- AP 蹦床：编译成裸二进制嵌进内核（build.sh 先出 smp_ap.bin） ---- */
extern const u8 ap_trampoline[];
extern const u8 ap_trampoline_end[];
asm(".section .rodata\n"
    ".global ap_trampoline, ap_trampoline_end\n"
    "ap_trampoline:\n"
    ".incbin \"kernel/smp_ap.bin\"\n"
    "ap_trampoline_end:\n"
    ".previous\n");

void smp_ap_main(void);                 /* AP 的 C 入口（本文件尾部） */

/* 把 C 入口地址回填进蹦床的 0xDEADC0DEDEADC0DE 占位符 */
static void patch_entry(void) {
    u8 magic[8] = {0xDE,0xC0,0xAD,0xDE,0xDE,0xC0,0xAD,0xDE};
    u32 n = (u32)(ap_trampoline_end - ap_trampoline);
    for (u32 i = 0; i + 8 <= n; i++) {
        int hit = 1;
        for (int j = 0; j < 8; j++)
            if (ap_trampoline[i + j] != magic[j]) { hit = 0; break; }
        if (hit) {
            /* 注意：要回填的是函数"地址值"，不是函数体前 8 字节——
               &smp_ap_main 就是函数入口本身，直接拷它等于把代码
               字节当指针灌进去（v1.62 首版踩过，AP 一跳就飞） */
            u64 entry = (u64)smp_ap_main;
            mem_copy((void *)(AP_TRAMP_ADDR + i), &entry, 8);
            return;
        }
    }
}

/* ---- 唤醒一个 AP：INIT → 等 10ms → SIPI（向量 7 → 0x7000） ---- */
static void wakeup_ap(u8 apic_id) {
    lapic_write(LAPIC_ICR_HI, (u32)apic_id << 24);
    lapic_write(LAPIC_ICR_LO, 0x4500);          /* INIT IPI */
    pit_delay_10ms();
    for (int attempt = 0; attempt < 2 && !ap_online; attempt++) {
        lapic_write(LAPIC_ICR_HI, (u32)apic_id << 24);
        lapic_write(LAPIC_ICR_LO, 0x4600 | (AP_TRAMP_ADDR >> 12));  /* SIPI */
        for (int i = 0; i < 100 && !ap_online; i++)
            pit_delay_10ms();                   /* 最多等 1 秒 */
    }
}

/* ---- AP 的 C 入口：装 IDT、开自己的 LAPIC + 本地定时器，然后停机待命。
   v1.63 起定时器中断会进每核调度器（isr.asm 的 ap_timer_stub →
   ap_sched_tick），这里只管把闹钟上好。 ---- */
void smp_ap_main(void) {
    gdt_ap_load();                       /* v1.89.35：先换内核 GDT+TSS（蹦床小表只够蹦床用） */
    idt_ap_load();                       /* AP 的 IDTR 复位后是空的，先装表 */
    lapic_write(LAPIC_SPURIOUS, 0xFF | (1 << 8));       /* 使能 LAPIC */
    lapic_write(LAPIC_TIMER_DCR, 0xB);                  /* ÷16，与校准一致 */
    lapic_write(LAPIC_TIMER_LVT, AP_TIMER_VEC | (1 << 17)); /* 周期模式 */
    lapic_write(LAPIC_TIMER_ICR, lapic_ticks_10ms);     /* 与 PIT 同节奏 100Hz */
    ap_online++;
    asm volatile("sti");
    for (;;)
        asm volatile("hlt");            /* 睡等闹钟：每 10ms 被自己的定时器叫醒去调度 */
}

/* ---- 总入口：kmain 里 net_init 之后调（vm_map_device 已可用） ---- */
void smp_init(void) {
    u32 a, b, c, d;
    asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1));
    if (!(d & (1 << 9))) {              /* CPUID leaf1 EDX bit9 = 有 APIC */
        printf("SMP: no local APIC, single core.\n");
        return;
    }

    vm_map_device(LAPIC_BASE);          /* LAPIC 的 MMIO 挂进第 4 GB 段 */
    lapic = (volatile u32 *)LAPIC_BASE;

    madt_scan();
    lapic_ticks_10ms = lapic_calibrate();
    ioapic_init();                       /* v1.63：老三样 IRQ 改接 IOAPIC，8259 退役 */

    /* BSP 的 LAPIC 也使能（spurious 向量 0xFF），发 IPI 的前提 */
    lapic_write(LAPIC_SPURIOUS, 0xFF | (1 << 8));

    /* 蹦床上岗：拷到 0x7000、回填 C 入口、逐个唤醒 AP */
    mem_copy((void *)AP_TRAMP_ADDR, ap_trampoline,
             (u32)(ap_trampoline_end - ap_trampoline));
    patch_entry();

    u32 self_id = lapic_read(LAPIC_ID) >> 24;
    for (u32 i = 0; i < cpu_count && i < 8; i++)
        if (ap_ids[i] != self_id)       /* 自己不用唤（BSP 已在跑） */
            wakeup_ap((u8)ap_ids[i]);

    printf("SMP: %d cpu(s), AP online %d, lapic timer %d/10ms\n",
           cpu_count, ap_online, lapic_ticks_10ms);
}

/* ---- smp 命令的查询口（shell.c 调） ---- */

/* shell.c 的 L 是 static，这里自带一份（读同一个语言标志） */
extern int shell_lang(void);
static const char *L(const char *en, const char *cn) {
    return shell_lang() ? cn : en;
}

void smp_status(void) {
    SHSTK_ENTER();                /* v1.64：影子栈保护示范——真函数也插桩 */
    u32 self_id = lapic ? (lapic_read(LAPIC_ID) >> 24) : 0;
    printf(L("smp: %d cpu(s) by MADT, AP online %d, irq via %s\n",
             "SMP：MADT 数出 %d 核，AP 已上线 %d，中断走 %s\n"),
           cpu_count, ap_online,
           L(ioapic_mode ? "IOAPIC" : "8259 PIC", ioapic_mode ? "IOAPIC" : "8259"));
    printf(L("bsp lapic id %x, ap heartbeat %d ticks\n",
             "BSP LAPIC 号 %x，AP 心跳 %d 拍\n"), self_id, ap_ticks);
    /* v1.63：报一下两颗核手上各拿着什么任务 */
    extern int sched_core_task(int core);
    for (int c = 0; c < (int)cpu_count && c < 2; c++) {
        const char *name = "idle";
        int t = sched_core_task(c);
        if (t >= 0) {
            const char *n = 0;
            if (sched_info(t, &n, 0, 0)) name = n;
        }
        printf(L("core %d running: %s\n", "%d 号核在跑：%s\n"), c, name);
    }
    (void)SHSTK_RET();
}
