/* ============================================================
 * MiniOS v1.0 — 任务调度器（8 槽，动态建任务 + kill + 优先级）
 * 计时器中断每 tick 进来一次（100Hz）。
 * v1.0：任务带名字和优先级（1-5），优先级 = 连续占有的
 * tick 数（加权轮转）；kill 命令能收掉用户任务。
 * 上下文切换：中断包装器把寄存器存在任务自己的栈上，
 * sched_tick 只负责交换栈指针。
 * sched_spawn：现场分配栈、伪造一份「刚被中断」的现场，
 * 下一个轮到它时 iret 直接进新任务。
 * v1.63 — 每核调度：任务表加归属核字段（core），两颗核各自
 * 的定时器各进各的调度器（BSP=PIT 经 IOAPIC，AP=LAPIC 本地
 * 定时器），只在自家任务里轮转。shell 和用户进程归 BSP，
 * heartbeat 归 AP。切换封锁（hold）也按核分开记账。
 * ============================================================ */
#include "kernel.h"

volatile u32 sys_ticks = 0;
volatile u32 sched_ready = 0;    /* v1.63：BSP 建好任务后置 1，AP 调度器才开工 */

/* ---- v1.40：CMOS RTC → Unix 纪元秒（真实墙钟） ----
 * 之前时间系统调用只回「开机以来」的秒数，进程眼里的现在是
 * 1970-01-01，mbedTLS 验证书直接判 BADCERT_FUTURE。QEMU 把
 * CMOS 设成主机 UTC，读出来换算成纪元秒即可。UIP 忙等最多
 * 2ms；BCD/12h 模式按寄存器 B 的配置走；天数用 days_from_civil。 */
static u8 cmos_r(u8 r) { outb(0x70, r); return inb(0x71); }
static u8 from_bcd(u8 v) { return (u8)((v & 0x0F) + (v >> 4) * 10); }

u64 rtc_wall_secs(void) {
    while (cmos_r(0x0A) & 0x80) ;           /* 等更新周期结束 */
    u8 sec = cmos_r(0x00), min = cmos_r(0x02), rawh = cmos_r(0x04);
    u8 day = cmos_r(0x07), mon = cmos_r(0x08), yr = cmos_r(0x09);
    u8 cent = cmos_r(0x32), regb = cmos_r(0x0B);
    if (!(regb & 0x04)) {                   /* BCD 模式 */
        sec = from_bcd(sec); min = from_bcd(min);
        day = from_bcd(day); mon = from_bcd(mon); yr = from_bcd(yr);
        if (cent) cent = from_bcd(cent);
    }
    int hour;
    if (regb & 0x02)                        /* 24 小时制 */
        hour = (regb & 0x04) ? rawh : from_bcd(rawh);
    else {                                  /* 12 小时制：bit7 = PM */
        hour = (regb & 0x04) ? (rawh & 0x7F) : from_bcd(rawh & 0x7F);
        if ((rawh & 0x80) && hour < 12) hour += 12;
        if (!(rawh & 0x80) && hour == 12) hour = 0;
    }
    long y = (cent ? cent : 20) * 100L + yr;
    long t = y - (mon <= 2 ? 1 : 0);        /* days_from_civil */
    long era = (t >= 0 ? t : t - 399) / 400;
    long yoe = t - era * 400;
    long doy = (153 * (mon + (mon > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long days = era * 146097 + doe - 719468;
    return (u64)days * 86400ULL + (u64)hour * 3600ULL + (u64)min * 60ULL + sec;
}

/* v1.89.1：8→64——火狐多线程（几十个 pthread）把 8 个调度槽
   吃光后 sched_add_task 回 -1，proc_do_clone 转 -EAGAIN，
   glibc PR_CreateThread failed 自杀（e26b 实锤）。 */
#define MAX_TASKS 64
struct task {
    u64 rsp;                    /* 0 = 空槽 */
    const char *name;
    u8 prio;                    /* 1-5，= 每轮连续占有的 tick 数 */
    u8 core;                    /* v1.63：归属核（0=BSP，1=AP）——各核只在自家任务里轮转 */
    u64 *stack_base;            /* 动态任务的栈，kill 时归还 */
    void *proc;                 /* v1.18：挂的进程档案，0 = 内核任务 */
};
static struct task tasks[MAX_TASKS];
/* v1.63：每核各自的「当前任务」和占有权。BSP 从 shell 起步，
   AP 从 heartbeat 起步（tasks_init 里对好号）。 */
static int cur_core[2] = {0, 1};
static int slice_left[2] = {1, 1};
static int ap_entered = 0;      /* v1.63：AP 是否已跳进自己的第一个任务 */
static int dead[MAX_TASKS];     /* v1.18：任务跑完了，等下个 tick 收尸 */

/* ---- v1.69：阻塞/唤醒状态机 ----
 * blocked[i]=1 的任务调度器不排班（跳过不烧时间片），等条件
 * 成立的一方 sched_wake_* 叫醒；wchan 记等待原因，tasks 命令
 * 能看见「谁在等什么」。唤醒时不用补时间片——排班换人时
 * slice_left 一律按 prio 重装，阻塞多久都不吃亏。 */
/* v1.89.48 越界哨兵：blocked[] 两侧金丝雀（r2233_4 判读——task 2 无
 * [wake]/[pw+]/[pwx] 却被摘牌复活上台，全库清牌路径全带打印，唯一
 * 无声路径=野写越界）。金丝雀落 0xA5/0x5A，每 tick 校验，[bg] 即
 * 邻近越界写现行。BSS 布局不保证相邻，命中是实锤、不命中不排除。 */
static u8 blk_guard_lo[8];
static u8 blocked[MAX_TASKS];
static u8 blk_guard_hi[8];
/* v1.89.48：合法解牌流水号——sched_wake_slot 每次真清 blocked 时
 * bump。[ub] 探针据此对账：blocked 1→0 而 wake_seq 没动 = 无账解牌。 */
static u8 wake_seq[MAX_TASKS];
static const char *wchan[MAX_TASKS];
/* v1.89.26：睡前的唤醒不丢——waker 在目标还没 block 时到的 wake
 * 记在这本账上，目标下次 sched_block 时销账直接不睡（回去复查
 * 条件）。停滞族根因之一就是这里丢账：WAIT 挂号到 sched_block
 * 之间隔着慢速串口打印，-smp 2 下 waker 的 WAKE 落进窗口就被
 * 「没睡就不吵」一口吞掉，等待者睡到天荒地老。 */
static u8 pending_wake[MAX_TASKS];

/* v1.89.28：调度器丢任务案探针账本——last_run=任务上次成为 runnable
 * （spawn/唤醒）或被排班的 tick；starved_rep=饥饿告警已报标记（每轮
 * 事件只报一次，防刷屏）。排班/唤醒/收尸三处销账。 */
static u32 last_run[MAX_TASKS];
static u8 starved_rep[MAX_TASKS];
static void ptag(const char *s, int v) { serial_puts(s); serial_putint(v); }
/* v1.89.56 [rx] 读点界内哨兵：r142233_2 崩链还原（2026-12-13）实锤崩在
 * do_sched_tick 读路径（CR2=0x4b771eb 垃圾指针同值复现、崩点 RIP 落在
 * jmp 指令中段=控制流被带歪）。tick 内真正解引用外部指针的只有打印
 * 路径的 tasks[].name / wchan[]——坏指针进 serial_puts 即二次 #PF，
 * 第一现场反被抹掉。本哨兵只验界不解引用：内核映像+数据区
 * [0x400000, 0x40c0000)，字符串字面量全在此区间；越界即打 [rx] 留证
 * 并以 "?" 代替，把崩场留给真正的第一现场。纯观察不修账。 */
static int ptr_kernel_sane(u64 p) {
    return p >= 0x400000UL && p < 0x40c0000UL;
}
static void puts_sane(const char *p) {
    if (p && !ptr_kernel_sane((u64)p)) {
        serial_puts("[BAD:"); serial_puthex64((u64)p); serial_puts("]");
        return;
    }
    serial_puts(p ? p : "?");
}
static void sched_note_runnable(int slot) {
    last_run[slot] = sys_ticks;
    starved_rep[slot] = 0;
}

static u64 stack_a[2048] __attribute__((aligned(16)));
static u64 stack_b[2048] __attribute__((aligned(16)));

/* v1.60 KPTI：白名单取址口——shell 任务内核栈。enter_user 的 iret 帧
 * 就压在 stack_a 上（shell.c 经 run_cmd → enter_user），换影子 CR3 后
 * iretq 要从它弹帧，不进白名单必 #PF→#DF 三重故障。 */
u64 kpti_shell_stack_addr(void) { return (u64)stack_a; }
#define SPAWN_STACK_U64 1024          /* 动态任务栈：8KB */

/* 汇编例程：切到指定栈帧并 iretq 进任务，不返回 */
extern void start_task(u64 rsp);

/* 在栈顶伪造一份「刚被中断」的现场，iret 后直接进 fn */
static u64 *build_frame(u64 *sp, void (*fn)(void), u64 runtime_rsp) {
    *--sp = 0x10;                 /* SS */
    *--sp = runtime_rsp;          /* RSP：任务自己的运行栈 */
    *--sp = 0x202;                /* RFLAGS：开中断 */
    *--sp = 0x18;                 /* CS：64 位代码段 */
    *--sp = (u64)fn;              /* RIP */
    for (int i = 0; i < 15; i++)  /* rax rcx rdx rsi rdi r8-r11 + rbx rbp r12-r15 */
        *--sp = 0;
    *--sp = 0;                    /* 包装器跳过的槽位 */
    return sp;
}

void tasks_init(void) {
    u64 *ta = stack_a + 2048;
    u64 *tb = stack_b + 2048;
    tasks[0].rsp = (u64)build_frame(ta, task_shell, (u64)(stack_a + 1024));
    tasks[0].name = "shell";   tasks[0].prio = 2; tasks[0].stack_base = 0;
    tasks[1].rsp = (u64)build_frame(tb, task_heartbeat, (u64)(stack_b + 1024));
    tasks[1].name = "heartbeat"; tasks[1].prio = 1; tasks[1].stack_base = 0;
    for (int i = 2; i < MAX_TASKS; i++)
        tasks[i].rsp = 0;         /* 空槽，等 spawn 来填 */
    for (int i = 0; i < MAX_TASKS; i++) {
        tasks[i].proc = 0;        /* v1.18：内核任务没有进程档案 */
        tasks[i].core = 0;        /* v1.63：默认归 BSP */
        dead[i] = 0;
        blocked[i] = 0;           /* v1.69：状态机账本清零 */
        wchan[i] = 0;
        pending_wake[i] = 0;      /* v1.89.26：唤醒待领账本一并清零 */
        last_run[i] = 0; starved_rep[i] = 0;   /* v1.89.28：探针账本清零 */
        wake_seq[i] = 0;          /* v1.89.48：解牌流水号清零 */
    }
    for (int k = 0; k < 8; k++) { /* v1.89.48：金丝雀落印 */
        blk_guard_lo[k] = 0xA5;
        blk_guard_hi[k] = 0x5A;
    }
    tasks[1].core = 1;            /* v1.63：heartbeat 搬到 AP——两颗核都有活干 */
    shstk_init();                 /* v1.64：影子栈账本清零（各槽全空） */
    cur_core[0] = 0;
    cur_core[1] = 1;
    slice_left[0] = tasks[0].prio;
    slice_left[1] = tasks[1].prio;
    sched_ready = 1;              /* v1.63：任务表就位，AP 调度器可以开工了 */
    start_task(tasks[0].rsp);     /* 不返回 */
}

/* 现场造一个新任务：找空槽 → 借 8KB 栈 → 伪造现场。
   返回任务号；没槽或没内存返回 -1/-2 */
int sched_spawn(void (*fn)(void)) {
    int slot = -1;
    for (int i = 2; i < MAX_TASKS; i++)
        if (tasks[i].rsp == 0) { slot = i; break; }
    if (slot < 0) return -1;
    u64 *st = kmalloc(SPAWN_STACK_U64 * 8);
    if (!st) return -2;
    u64 *top = st + SPAWN_STACK_U64;
    /* 运行栈留一半，现场画在栈顶 */
    tasks[slot].rsp = (u64)build_frame(top, fn, (u64)(st + SPAWN_STACK_U64 / 2));
    tasks[slot].name = "user";
    tasks[slot].prio = 1;
    tasks[slot].core = 0;         /* v1.63：用户任务归 BSP（ring3/KPTI 只在 BSP 玩） */
    tasks[slot].stack_base = st;
    tasks[slot].proc = 0;
    shstk_reset(slot);            /* v1.64：新任务影子栈从空账本起步 */
    blocked[slot] = 0; wchan[slot] = 0;   /* v1.69：新任务从可跑状态起步 */
    pending_wake[slot] = 0;               /* v1.89.26：新槽不领旧账 */
    sched_note_runnable(slot);            /* v1.89.28：runnable 起算 */
    return slot;
}

/* ---- v1.18：进程任务登记 ----
 * proc.c 已经把子进程的 9 寄存器现场画在它自己的内核栈上，
 * 这里只补调度槽：4KB 放 iret 帧 + 15 个寄存器（收尸时归还），
 * RIP 指向 child_trampoline，RSP 指向那张现场。 */
int sched_free_slot(void) {
    for (int i = 2; i < MAX_TASKS; i++)
        if (tasks[i].rsp == 0) return i;
    return -1;
}

int sched_add_task(void *proc, u64 runtime_rsp, void (*rip)(void), const char *name) {
    int slot = sched_free_slot();
    if (slot < 0) return -1;
    u64 *st = kmalloc(4096);
    if (!st) return -2;
    u64 *sp = st + 512;
    *--sp = 0x10;                 /* SS */
    *--sp = runtime_rsp;          /* RSP：进程自己的内核栈上的 syscall 现场 */
    *--sp = 0x202;                /* RFLAGS */
    *--sp = 0x18;                 /* CS：内核段（trampoline 在 ring 0 跑） */
    *--sp = (u64)rip;             /* RIP */
    for (int i = 0; i < 15; i++) *--sp = 0;
    *--sp = 0;                    /* 跳过槽位 */
    tasks[slot].rsp = (u64)sp;
    tasks[slot].name = name;
    tasks[slot].prio = 1;
    tasks[slot].core = 0;         /* v1.63：进程任务归 BSP */
    tasks[slot].stack_base = st;
    tasks[slot].proc = proc;
    shstk_reset(slot);            /* v1.64：新任务影子栈从空账本起步 */
    blocked[slot] = 0; wchan[slot] = 0;   /* v1.69：新任务从可跑状态起步 */
    pending_wake[slot] = 0;               /* v1.89.26：新槽不领旧账 */
    sched_note_runnable(slot);            /* v1.89.28：runnable 起算 */
    return slot;
}

/* v1.89.45 [dm] dead 账本写入留痕：r0061 判读③——dead[2] 黑标记
 * 3/3 崩溃轮复现且无合法写入方。合法写入从此逐笔留痕，与 [dt]
 * 变迁审计对账：[dt] 报了变迁却没有对应 [dm]，即野写实锤。 */
void sched_mark_dead(void) {
    int i = cur_core[smp_cur_core()];
    serial_puts("[dm] self i="); serial_putint(i);
    serial_puts(" c="); serial_putint(smp_cur_core());
    serial_puts("\n");
    dead[i] = 1;
}
int  sched_cur_task(void) { return cur_core[smp_cur_core()]; }

/* v1.67：按进程档案指针对号标记死亡——主进程退场收全家线程用
 * （线程自己不在跑，没法调 sched_mark_dead，得从外面点名） */
void sched_kill_by_proc(void *proc) {
    for (int i = 0; i < MAX_TASKS; i++)
        if (tasks[i].rsp && tasks[i].proc == proc) {
            serial_puts("[dm] kill i="); serial_putint(i);
            serial_puts("\n");
            dead[i] = 1; return;
        }
}

/* v1.67：主进程档案挂到 shell 任务（0 号槽）——
 * proc_create_main 登记主进程后调用。以前 0 号槽的 proc 一直是 0，
 * do_sched_tick 的「档案没变就不切」判断把主进程漏在切换之外：
 * 切到线程任务时不存主进程的 FS.base，切回来还把 TLS 清成 0，
 * 线程 1 首次上 CPU 就拿着垃圾现场跑飞。 */
void sched_task0_set_proc(void *proc) { tasks[0].proc = proc; }

/* ---- v1.69：阻塞/唤醒状态机 ----
 * sched_block：当前任务挂起。调用方（wait4/futex 的等待循环）
 * 紧接着 sti+hlt——下个时钟中断调度器看见 BLOCKED 就地把任务
 * 切走（现场照常存进 tasks[cur].rsp），不再让它空转烧片。
 * 条件成立的一方调 sched_wake_*，任务才重新排班；醒来后等待
 * 循环复查条件，不成立（假醒）就再挂回去。 */
void sched_block(const char *chan) {
    int my = smp_cur_core();
    int cur = cur_core[my];
    /* v1.89.26：睡前先查唤醒待领账——block 还没挂牌时到的 wake
     * 都记在 pending_wake 上（sched_wake_slot），这里销账直接不睡，
     * 回到调用方的等待循环复查条件。窗口②的堵法。 */
    if (pending_wake[cur]) {
        pending_wake[cur] = 0;
        serial_puts("[pwx] task="); serial_putint(cur); serial_puts("\n");
        return;
    }
    blocked[cur] = 1;
    wchan[cur] = chan;
    /* v1.89.10 诊断（e26r）：阻塞原因串口镜像——e26q 里 firefox 主
     * 进程在 glxtest exit 0 后无声消失，既不在 futex/vfork（那两处
     * 自带打印）也不见尸，先把每笔阻塞亮出来。 */
    serial_puts("[blk] task="); serial_putint(cur);
    serial_puts(" chan="); serial_puts(chan ? chan : "?"); serial_puts("\n");
}

void sched_wake_slot(int slot) {
    if (slot < 0 || slot >= MAX_TASKS || !tasks[slot].rsp) return;
    if (!blocked[slot]) {
        /* v1.89.26：没睡也不丢——记到待领账上，目标下次
         * sched_block 时销账不睡。原来这里直接 return，等于把
         * 落在「挂号→block」窗口里的 WAKE 扔掉（停滞族根因）。 */
        pending_wake[slot] = 1;
        /* v1.89.27 [pw+] 探针：落账留痕——停滞对账时 [pw+] 后既无
         * [pwx]（销账）也无 [wake]（当面唤醒）= 账记了没人领。 */
        serial_puts("[pw+] slot="); serial_putint(slot); serial_puts("\n");
        /* v1.89.26 双查：目标可能恰在 sched_block 查账与置
         * blocked 之间——账记下了它却已睡下，再没人看这本账。
         * 重读 blocked，已睡下就当面销账走正常唤醒。 */
        if (blocked[slot]) {
            pending_wake[slot] = 0;
            blocked[slot] = 0;
            wchan[slot] = 0;
            wake_seq[slot]++;            /* v1.89.48：解牌记账（[ub] 对账用） */
            sched_note_runnable(slot);   /* v1.89.28：runnable 起算 */
            serial_puts("[wake] task="); serial_putint(slot); serial_puts("\n");
        }
        return;
    }
    blocked[slot] = 0;
    wchan[slot] = 0;
    wake_seq[slot]++;                    /* v1.89.48：解牌记账（[ub] 对账用） */
    pending_wake[slot] = 0;              /* v1.89.26：正常唤醒销旧账 */
    sched_note_runnable(slot);           /* v1.89.28：runnable 起算 */
    /* 若它恰好还是某颗核的「当前」（刚 block 还没来得及被切走，
     * 叫醒的又是中断现场），清了标记即可——下个 tick 它照常
     * 恢复，等待循环自己复查条件。 */
    serial_puts("[wake] task="); serial_putint(slot); serial_puts("\n");
}

void sched_wake_proc(void *proc) {
    for (int i = 0; i < MAX_TASKS; i++)
        if (tasks[i].rsp && tasks[i].proc == proc) { sched_wake_slot(i); return; }
}

int sched_task_blocked(int slot) {
    if (slot < 0 || slot >= MAX_TASKS || !tasks[slot].rsp) return 0;
    return blocked[slot];
}


/* v1.63：smp 命令用——查某颗核当前拿的任务号，没开工返回 -1 */
int sched_core_task(int core) {
    if (core < 0 || core > 1 || !sched_ready) return -1;
    return cur_core[core];
}

/* v1.0：收掉一个任务（不许杀 shell/心跳，不许自杀）。
   返回 0 成功；-1 没这个任务；-2 系统任务；-3 是我自己；
   -4 v1.18：进程任务要用 kill(2) 系统调用收，不走这 */
int sched_kill(int n) {
    int my = smp_cur_core();
    if (n < 0 || n >= MAX_TASKS || tasks[n].rsp == 0) return -1;
    if (n < 2) return -2;
    if (n == cur_core[my]) return -3;
    if (tasks[n].proc) return -4;
    kfree(tasks[n].stack_base);
    tasks[n].rsp = 0;
    tasks[n].name = 0;
    tasks[n].stack_base = 0;
    shstk_reset(n);               /* v1.64：杀任务也清影子栈账本 */
    blocked[n] = 0; wchan[n] = 0; /* v1.69：槽位回收，状态一并清 */
    pending_wake[n] = 0;          /* v1.89.26：待领唤醒一并作废 */
    return 0;
}

/* v1.59：任务管理器用——读 i 号任务信息，1=在位，0=空槽 */
int sched_info(int i, const char **name, int *prio, int *running) {
    if (i < 0 || i >= MAX_TASKS || tasks[i].rsp == 0) return 0;
    if (name) *name = tasks[i].name;
    if (prio) *prio = tasks[i].prio;
    if (running) *running = (cur_core[0] == i || cur_core[1] == i);
    return 1;
}

/* v1.0：调优先级（1-5）。返回 0 成功，-1 没这个任务 */
int sched_setprio(int n, int p) {
    if (n < 0 || n >= MAX_TASKS || tasks[n].rsp == 0) return -1;
    if (p < 1) p = 1;
    if (p > 5) p = 5;
    tasks[n].prio = (u8)p;
    /* v1.63：哪颗核正跑它就改哪颗核的占有权 */
    if (n == cur_core[0]) slice_left[0] = p;
    if (n == cur_core[1]) slice_left[1] = p;
    return 0;
}

/* 每次计时器中断调用：记下当前栈，换下一个任务 */
/* v1.29：hold_sched 改成嵌套计数——原来是绝对赋值，谁最后调
 * sched_hold(0) 谁说了算。教训：shell 用 hold(1) 包住整条命令，
 * 心跳任务打印完自己的小关键区一调 hold(0)，就把 shell 的大关键区
 * 顺手拆了（linux8 能跑通纯属心跳开过火，linux11 跑得快心跳没来得及
 * 开火，fork 出的子进程就永远排不上队，父进程 wait 死等）。
 * 现在配对递增递减，真正的「解除」用 sched_hold_release。
 * v1.63：封锁账本按核分开——shell 在 BSP 封锁不影响 AP 换任务，
 * 反过来也一样；谁调的记谁家（按 LAPIC 号认核）。 */
static int hold_sched[2];    /* >0=该核禁止切换（打印关键区，防两条输出互相穿插） */

void sched_hold(int on) {
    int my = smp_cur_core();
    if (on) hold_sched[my]++;
    else if (hold_sched[my] > 0) hold_sched[my]--;
}

/* v1.29：彻底解除切换封锁——前台用户程序上 CPU 前调用。
 * 程序要 fork 子进程，子进程能不能被调度不能赌心跳有没有开过火。 */
void sched_hold_release(void) { hold_sched[smp_cur_core()] = 0; }

/* v1.14 调试：帧完整性检查。
 * tasks[cur].rsp 指向「跳过槽位」，布局（低→高）：
 *   P[0]=跳过槽 P[1..15]=r15..rax P[16]=RIP P[17]=CS P[18]=RFLAGS
 *   P[19]=RSP P[20]=SS（仅用户态中断有后两个）
 * 内核帧 CS=0x18/0x50 直接放行；用户帧跟踪 CS 转变点。
 * 默认关闭（回归已通过）；排查调度帧问题时把 SCHED_DEBUG 改 1 重建。 */
#define SCHED_DEBUG 0
extern u64 dbg_last_sysc;
static u64 dbg_prev_cs = 0;

#if SCHED_DEBUG
static void frame_check(const char *when, int idx, u64 *P) {
    u64 cs = P[17];
    if (cs == 0x18 || cs == 0x50) return;    /* 内核帧 */
    if (cs == dbg_prev_cs) return;           /* 没变化不刷屏 */
    dbg_prev_cs = cs;
    sched_hold(1);
    console_set_color(0x0E);
    printf("[dbg] %s t%d task%d CS=%x RFL=%x RIP=%x RSP=%x SS=%x sysc=%x\n",
           when, sys_ticks, idx, cs, P[18], P[16], P[19], P[20],
           dbg_last_sysc);
    console_set_color(0x0F);
    sched_hold(0);
}
#define FRAME_CHECK(when, idx, P) frame_check(when, idx, P)
#else
#define FRAME_CHECK(when, idx, P) ((void)0)
#endif

/* v1.63：每核调度主体。BSP 的 PIT（经 IOAPIC）进 0 号核，
   AP 的 LAPIC 本地定时器进 1 号核——同一套账本，各转各的。 */

/* v1.89.34：[bf] 坏帧检测（v1.89.31~33）摘除——10:23 班定谳其零命中、
 * 无侦测力（坏帧生成于 do_sched_tick 进门扫描之后窗口），腾出闸门
 * text 空间给 [ts]/[zo] 双哨兵。历史结论存 knowledge.md 停滞案条目。 */

/* v1.89.34 [ts] 任务表哨兵：每 tick 全表核对 tasks[i].rsp 是否仍落在
 * 各自栈区间内（静态栈 stack_a/stack_b，或 stack_base 记账的 kmalloc 栈）。
 * 依据（10:23 班定谳）：两轮重启故障 SP 全落内核堆基 0x3E00008~0x3e000c0
 * （首块头部+早期数据区），即 tasks[cur].rsp 被写成堆指针后经
 * ap_timer_stub 的 mov rsp,rax 上任摔死。全部合法写入点（build_frame/
 * rsp-8/收尸清零）都在栈区间内，本审计零误报。纯观察，不改调度行为。
 * v1.89.34a 白名单修订（12:23 班首轮实测教训）：syscall/syscall 进入
 * 路径上被 tick 打断的任务，其现场合法落在 sys_stack（TSS rsp0 中断栈）
 * 或 sysc_stack（syscall 栈，linuxabi.c 32KB）——首轮两处 [ts] 命中
 * （rsp=0x4060d58 入 sys_stack、0x4077478 入 sysc_stack）即此误报，
 * 重启后时代 shell vfork 中被打断所致。两张栈入白名单后零误报。 */
extern u64 kpti_stack_addr(void);          /* gdt.c：sys_stack 基址（8KB） */
extern u64 kpti_sysc_stack_addr(void);     /* linuxabi.c：sysc_stack 基址（32KB） */
static u8 ts_n = 0;
static void ts_audit(void)
{
    if (ts_n >= 8) return;
    u64 ss_lo = kpti_stack_addr(),  ss_hi = ss_lo + 8192;    /* sys_stack[1024] */
    u64 sc_lo = kpti_sysc_stack_addr(), sc_hi = sc_lo + 32768; /* sysc_stack[4096] */
    for (int i = 0; i < MAX_TASKS; i++) {
        u64 rsp = tasks[i].rsp;
        if (!rsp) continue;
        /* v1.89.35：在跑任务跳过（16:23 班 r1423 判读定谳的第二类缺口）。
         * 双核「当前」任务的 tasks[i].rsp 是上次切走时的旧帧，不维护
         * 实时值，两类实测命中都属此列：i=0 shell 在用户态时账本落
         * 用户区顶；i=2 进程任务被中断在进程内核栈（proc.c 另一块
         * kmalloc，不在槽栈白名单）上，账本落槽栈下方堆区。跳过双核
         * 在跑任务后，剩余命中=真账本踩踏，哨兵零误报。 */
        if (i == cur_core[0] || i == cur_core[1]) continue;
        if (rsp >= ss_lo && rsp < ss_hi) continue;   /* syscall 进门暂态 */
        if (rsp >= sc_lo && rsp < sc_hi) continue;   /* syscall 栈暂态 */
        u64 lo, hi;
        if (tasks[i].stack_base) {
            lo = (u64)tasks[i].stack_base;
            hi = lo + SPAWN_STACK_U64 * 8;   /* spawn 8KB / add_task 4KB 统一按 8KB 上界 */
        } else if (i == 0) {
            lo = (u64)stack_a; hi = lo + sizeof(stack_a);
        } else if (i == 1) {
            lo = (u64)stack_b; hi = lo + sizeof(stack_b);
        } else {
            lo = hi = 0;   /* 槽位≥2 无栈记账但 rsp 非零：本身就是异常，落告警 */
        }
        if (rsp >= lo && rsp < hi) continue;
        ts_n++;
        serial_puts("[ts] i=");  serial_putint(i);
        serial_puts(" c=");      serial_putint((int)tasks[i].core);
        serial_puts(" rsp=");    serial_puthex64(rsp);
        serial_puts(" lo=");     serial_puthex64(lo);
        serial_puts(" t=");      serial_putint((int)sys_ticks);
        serial_puts("\n");
        if (ts_n >= 8) break;
    }
}

/* v1.89.43 [frchk]：AP iret 帧自检失败倾倒——「帧移位一槽」假说的现场
 * 实锤器（08:23 班交班件）。isr.asm ap_timer_stub 在恢复现场前查 iret
 * 帧的 CS 槽，非 0x18/0x33 即调到这里，倾倒全帧后返回照常 iretq
 * （崩不崩交给现场，证据已落串口）。frame 布局：[0..14]=r15..rax，
 * [15]=RIP [16]=CS [17]=RFLAGS [18]=RSP [19]=SS。 */
void ap_frame_check_fail(u64 *frame) {
    static int frchk_n = 0;
    static u64 frchk_t0 = 0;
    if (frchk_n >= 4) return;          /* 防风暴：最多倾倒 4 帧 */
    if (frchk_n == 0 || sys_ticks - frchk_t0 > 1000) frchk_t0 = sys_ticks;
    frchk_n++;
    ptag("[frchk] n=", frchk_n);
    serial_puts(" t="); serial_putint((int)sys_ticks);
    serial_puts(" core="); serial_putint((int)cur_core[1]);
    serial_puts("\n");
    serial_puts("  iret: RIP="); serial_puthex64(frame[15]);
    serial_puts(" CS=");  serial_puthex64(frame[16]);
    serial_puts(" RFL="); serial_puthex64(frame[17]);
    serial_puts(" RSP="); serial_puthex64(frame[18]);
    serial_puts(" SS=");  serial_puthex64(frame[19]);
    serial_puts("\n");
    static const char *rn[15] = {"r15","r14","r13","r12","rbp","rbx",
                                 "r11","r10","r9","r8","rdi","rsi",
                                 "rdx","rcx","rax"};
    for (int k = 0; k < 15; k++) {
        serial_puts("  "); serial_puts(rn[k]); serial_puts("=");
        serial_puthex64(frame[k]);
        serial_puts((k % 3 == 2) ? "\n" : "  ");
    }
}

static u64 do_sched_tick(int core, u64 rsp) {
    irq_eoi();                   /* v1.63：应答统一走 LAPIC（IOAPIC 模式）或 8259 */
    if (core == 0) sys_ticks++;
    else ap_ticks++;             /* v1.62 起的心跳账本：AP 每 tick 记一拍 */
    /* v1.89.42：AP 每 tick 重载 CR3 兜底——内核页表运行期变更（用户
     * 程序装载/堆增长/页表池分配）从不向 AP 击落，AP 自蹦机时代后
     * 也不重载 CR3，陈旧翻译在 v1.89.41 给 AP 开缓存后即刻化
     * （r0052 四崩：r1 gfx_scroll PF e=0008 CR2=0x2000、r3 CR2=
     * 0xffffffff 风暴、r5/r6 CS=0x50 蹦床残影）。每 tick 全量冲刷，
     * 陈旧翻译存活上限=1 个 tick；代价仅 AP 心跳自身的 TLB 重填。 */
    if (core == 1) {
        u64 cr3v;
        asm volatile("mov %%cr3, %0" : "=r"(cr3v));
        asm volatile("mov %0, %%cr3" :: "r"(cr3v));
    }
    if (!sched_ready)            /* 任务表还没建好（AP 早起）——只应答不调度 */
        return rsp - 8;           /* v1.89.43：地雷拆除——原 `return rsp` 少减 8，
                                     桩侧 add rsp,8 后现场整体上移一槽，iretq 把
                                     RFLAGS 当 CS 消费（GP e=0200=0x202&0xFFFC），
                                     与 08:23 班栈帧审计的算术实锤严丝合缝。
                                     正确账目：返回值须指向 skip 槽（call 压入的
                                     返回地址位），桩再 +8 跳过才落在 r15 槽。 */
    int cur = cur_core[core];
    ts_audit();                  /* v1.89.34 [ts]：任务表哨兵，抓 rsp 账本变坏 */
    if (core == 0 && (sys_ticks & 31) == 0)
        proc_kn_audit();         /* v1.89.54 [kn]：内核栈底金丝雀抽查 */
    /* v1.89.68 [txt] 内核文本金丝雀：r18967tx r1 实锤内核代码页运行期被
     * 改写——elf_load_disk_sl+0x2db 处一条合法 `mov $0x200000,%edi` 触发
     * #UD（v=06），即取指到的字节已不是链像原文。每 32 tick 对两页高危
     * 文本（0x4003000=elf_load_disk_sl 区、0x4004000=gfx_blit 区）求 64 位
     * 累加和，与首见基线比对，漂移即打 [txt] 现行（旧值/新值）。纯观察；
     * 若内核日后引入运行期改文本的合法补丁点，须在此登记豁免。 */
    /* v1.89.70 [txt2] rodata 金丝雀：r18969a 宿主侧 floodregs 15 帧全钉
     * probe_puts.loop 且 RDI=0x4027c32（rodata "[fx] t=" 槽位），洪流内容
     * " %" 节律在内核镜像与盘镜像均无源区=运行期污染内存被无限打印——
     * rodata 野写高度实锤。金丝雀扩第三页 0x4027000（rodata，含 [fx]
     * 字面量区 0x4027c00-0x4027c95），同拍同法比对；rodata 无合法运行期
     * 改写点，漂移即野写现行。 */
    /* v1.89.73 [txt3] 代码页第四钉：r18972b 六轮终判——v1.89.72 下崩/冻
     * 绝迹（6/6 存活）但风暴仍 2 次/轮，洪流串 pdI% R 与 cr2
     * 0xbb89eb79e7eed236 跨版本逐位不变且全静态镜像零命中；验尸入口
     * 采样 .text 两页+rodata 页全数=基线——污染页不在金丝雀覆盖内。
     * probe_puts(0x40055cc) 所在页 0x4005000（兼 pf_stub/timer_stub/
     * start_task，无合法运行期改写点）为头号嫌疑：代码被野写改打印
     * 指针即可解释「字面量页干净照样打洪流」。金丝雀扩第四页，
     * 漂移即 probe_puts 代码页野写定案。 */
    if (core == 0 && (sys_ticks & 31) == 0) {
        static u64 txt_o[4];
        static u8  txt_seen;
        volatile u64 *tp0 = (volatile u64 *)0x4003000UL;
        volatile u64 *tp1 = (volatile u64 *)0x4004000UL;
        volatile u64 *tp2 = (volatile u64 *)0x4027000UL;
        volatile u64 *tp3 = (volatile u64 *)0x4005000UL;
        u64 s0 = 0, s1 = 0, s2 = 0, s3 = 0;
        for (int k = 0; k < 512; k++) { s0 += tp0[k]; s1 += tp1[k]; s2 += tp2[k]; s3 += tp3[k]; }
        if (!txt_seen) {
            txt_seen = 1; txt_o[0] = s0; txt_o[1] = s1; txt_o[2] = s2; txt_o[3] = s3;
            serial_puts("[txt] b0="); serial_puthex64(s0);
            serial_puts(" b1="); serial_puthex64(s1);
            serial_puts(" b2="); serial_puthex64(s2);
            serial_puts(" b3="); serial_puthex64(s3);
            serial_puts("\n");
        } else if (s0 != txt_o[0] || s1 != txt_o[1] || s2 != txt_o[2] || s3 != txt_o[3]) {
            if (s0 != txt_o[0]) {
                serial_puts("[txt] t="); serial_putint((int)sys_ticks);
                serial_puts(" p=4003000 o="); serial_puthex64(txt_o[0]);
                serial_puts(" n="); serial_puthex64(s0);
                serial_puts("\n");
            }
            if (s1 != txt_o[1]) {
                serial_puts("[txt] t="); serial_putint((int)sys_ticks);
                serial_puts(" p=4004000 o="); serial_puthex64(txt_o[1]);
                serial_puts(" n="); serial_puthex64(s1);
                serial_puts("\n");
            }
            if (s2 != txt_o[2]) {
                serial_puts("[txt] t="); serial_putint((int)sys_ticks);
                serial_puts(" p=4027000 o="); serial_puthex64(txt_o[2]);
                serial_puts(" n="); serial_puthex64(s2);
                serial_puts("\n");
            }
            if (s3 != txt_o[3]) {
                serial_puts("[txt] t="); serial_putint((int)sys_ticks);
                serial_puts(" p=4005000 o="); serial_puthex64(txt_o[3]);
                serial_puts(" n="); serial_puthex64(s3);
                serial_puts("\n");
            }
            txt_o[0] = s0; txt_o[1] = s1; txt_o[2] = s2; txt_o[3] = s3;
        }
    }
    /* v1.89.74 [txt1] AP 侧字面量金丝雀：r18973a 终判——四页金丝雀（BSP
     * 视角）风暴轮全零漂移但洪流照打，双核锁步打印在案（69a floodregs
     * 双核同钉 probe_puts.loop，RDI=字面量槽位），AP TLB 陈旧实锤在案
     * （v1.89.42 方向未落码）。若 AP 的 TLB 停在旧映射，AP 读字面量
     * 槽位拿到的是旧物理页字节——BSP 金丝雀永远采不到（读的是新映射）。
     * v1.89.75：直读改共用符号 fx_t_lit（治本槽位，74 系 rodata 移位
     * 教训=红线：探针槽位每版从符号表重取）；拍点加密——风暴窗
     * （t≈260~320s，sys_ticks 26000~32000）内每 4 tick 拍，窗外保持
     * 32 tick，抓 AP 视角漂移的首次出现时刻。 */
    /* v1.89.76 [aps] BSP 触发 AP 同步拍：BSP 验尸窗口（洪流首印前）置
     * ap_shot_req，AP 调度循环见旗即连读 fx_t_lit 8 次打首/末值——把
     * AP 拍点从固定节拍拉到窗口边。迟到拍（窗口后）读净值亦有对表价值：
     * 若 AP 连迟到拍都读脏=AP 视角与 BSP 持续分裂（陈旧映射实锤升级）。 */
    if (core == 1 && ap_shot_req) {
        volatile u64 *lp = (volatile u64 *)(u64)fx_t_lit;
        u64 f = lp[0], l = f;
        for (int i = 0; i < 7; i++) l = lp[0];
        ap_shot_req = 0;
        serial_puts("[aps] t="); serial_putint((int)sys_ticks);
        serial_puts(" f="); serial_puthex64(f);
        serial_puts(" l="); serial_puthex64(l);
        serial_puts("\n");
    }
    {
        static u64 lit1_o;
        static u8  lit1_seen;
        int hot = (sys_ticks >= 26000 && sys_ticks <= 32000);
        if (core == 1 && (hot ? ((sys_ticks & 3) == 0) : ((sys_ticks & 31) == 8))) {
            volatile u64 *lp = (volatile u64 *)(u64)fx_t_lit;
            u64 v = *lp;
            if (!lit1_seen) { lit1_seen = 1; lit1_o = v; }
            else if (v != lit1_o) {
                serial_puts("[txt1] t="); serial_putint((int)sys_ticks);
                serial_puts(" o="); serial_puthex64(lit1_o);
                serial_puts(" n="); serial_puthex64(v);
                serial_puts("\n");
                lit1_o = v;
            }
        }
    }
    /* v1.89.68 [tc] 任务核绑定审计：用户任务创建即绑 BSP（sched.c
     * spawn/add 进程两处 core=0），全表唯一合法 core=1 槽=1 号心跳。
     * r18967tx 判读「AP 核跑用户任务 gfx_blit」的唯一账面通路=
     * tasks[i].core 被野写翻转。每 32 tick 全表扫槽位≥2 且 core!=0
     * 的现行，打槽号/核号/任务名。纯观察。 */
    if (core == 0 && (sys_ticks & 31) == 16) {
        static u8 tc_n;
        for (int i = 2; i < MAX_TASKS; i++) {
            if (tasks[i].rsp && tasks[i].core != 0 && tc_n < 12) {
                tc_n++;
                serial_puts("[tc] i="); serial_putint(i);
                serial_puts(" c="); serial_putint((int)tasks[i].core);
                serial_puts(" n="); puts_sane(tasks[i].name);
                serial_puts(" t="); serial_putint((int)sys_ticks);
                serial_puts("\n");
            }
        }
    }
    /* v1.89.45 [dt] dead 账本变迁审计：每 tick 全表对账 0→1 变迁，
     * 打槽号/两核当前任务/阻塞态/任务名。与 [dm] 写入留痕对账——
     * 变迁无对应 [dm] 即野写（r0061 判读⑦a：黑标记写入者追捕）。 */
    {
        static u8 dead_snap[MAX_TASKS];
        static u8 dt_n;
        for (int i = 0; i < MAX_TASKS; i++) {
            if (dead[i] && !dead_snap[i]) {
                dead_snap[i] = 1;
                if (dt_n < 40) {
                    dt_n++;
                    serial_puts("[dt] i="); serial_putint(i);
                    serial_puts(" c0="); serial_putint(cur_core[0]);
                    serial_puts(" c1="); serial_putint(cur_core[1]);
                    serial_puts(" blk="); serial_putint(blocked[i]);
                    serial_puts(" n="); puts_sane(tasks[i].name);
                    serial_puts("\n");
                }
            } else if (!dead[i]) dead_snap[i] = 0;
        }
    }
    /* v1.89.54 [pdw]/[ptw] 退役：r1315 复证批（开案以来最崩批 6/6）两级
     * 全程零命中，且 r1315 终判已把「pd/PTE 被清零」假说整体超越——
     * 终态崩点=坏栈 push 写穿的受害者（跳进内核函数中段执行垃圾），
     * 不是页表内容被砸。历史结论存 knowledge.md r1315 终判节；需要时
     * 从 wip v1.89.53 快照可整体找回。腾出闸门空间给 [kn] 金丝雀。 */
    /* v1.89.52 [pw4] arena 上层哨兵：r1306sm 冒烟轮判读——崩轮 [pdw]
     * （PD[32]）与 [ptw]（0x3E000 表 PTE[4..8]）两级全程零命中，取指
     * 仍 #PF @0x4006000（CR3=arena pml4）→ 破坏点再上一层：arena
     * PML4[0] 或 PDPTE[0] 被清零/改写（走断上层走不到 PD/PT，下层
     * 全部完好=两级哨兵静默的唯一直推解释）。每 tick 直读物理：
     * g_exec_pml4[0]（应=pdpt|7）与 g_exec_pdpt[0]（应=pd|7），值变
     * 即打 [pw4] t= w= o= n=（w=0 PML4[0] / w=1 PDPTE[0]）。首见打
     * 基线行。core==0 独占，纯观察。 */
    if (core == 0 && g_exec_pml4 && g_exec_pdpt) {
        static u64 pw4_o[2];
        static u8  pw4_seen;
        volatile u64 *PML4 = (volatile u64 *)g_exec_pml4;
        volatile u64 *PDPT = (volatile u64 *)g_exec_pdpt;
        u64 w0 = PML4[0], w1 = PDPT[0];
        if (!pw4_seen) {
            pw4_seen = 1; pw4_o[0] = w0; pw4_o[1] = w1;
            serial_puts("[pw4] pml4="); serial_puthex64(g_exec_pml4);
            serial_puts(" pdpt="); serial_puthex64(g_exec_pdpt);
            serial_puts(" e0="); serial_puthex64(w0);
            serial_puts(" d0="); serial_puthex64(w1);
            serial_puts("\n");
        } else if (w0 != pw4_o[0] || w1 != pw4_o[1]) {
            if (w0 != pw4_o[0]) {
                serial_puts("[pw4] t="); serial_putint((int)sys_ticks);
                serial_puts(" w=0 o="); serial_puthex64(pw4_o[0]);
                serial_puts(" n="); serial_puthex64(w0);
                serial_puts("\n");
            }
            if (w1 != pw4_o[1]) {
                serial_puts("[pw4] t="); serial_putint((int)sys_ticks);
                serial_puts(" w=1 o="); serial_puthex64(pw4_o[1]);
                serial_puts(" n="); serial_puthex64(w1);
                serial_puts("\n");
            }
            pw4_o[0] = w0; pw4_o[1] = w1;
        }
    }
    /* v1.89.60 [tss]/[idt]/[isc] 送达链三哨兵：r18959a r5 送达级死循环
     * （df_stub 未及取指即 #GP 套 #GP）头号嫌疑=野写打坏 TSS.ist1，
     * boot1 死因另添 IDT 被打坏实锤（野跳 0x4005000 取指 #PF→#UD）。
     * TSS/IDT 运行期均无合法写点，校验和值变即野写现行；[isc] ist1
     * 栈底金丝雀抓 #DF 深溢。core==0 每 tick，纯观察。 */
    if (core == 0) {
        static u64 tss_o[2], idt_o, isc_last;
        static u8  tss_seen;
        u64 t0 = tss_probe_sum(0), t1 = tss_probe_sum(1), ti = idt_probe_sum();
        if (!tss_seen) {
            tss_seen = 1; tss_o[0] = t0; tss_o[1] = t1; idt_o = ti;
            serial_puts("[tss] base t0="); serial_puthex64(t0);
            serial_puts(" t1="); serial_puthex64(t1);
            serial_puts(" idt="); serial_puthex64(ti);
            serial_puts("\n");
        } else {
            if (t0 != tss_o[0]) {
                serial_puts("[tss] t="); serial_putint((int)sys_ticks);
                serial_puts(" w=0 o="); serial_puthex64(tss_o[0]);
                serial_puts(" n="); serial_puthex64(t0);
                serial_puts("\n");
                tss_o[0] = t0;
            }
            if (t1 != tss_o[1]) {
                serial_puts("[tss] t="); serial_putint((int)sys_ticks);
                serial_puts(" w=1 o="); serial_puthex64(tss_o[1]);
                serial_puts(" n="); serial_puthex64(t1);
                serial_puts("\n");
                tss_o[1] = t1;
            }
            if (ti != idt_o) {
                serial_puts("[idt] t="); serial_putint((int)sys_ticks);
                serial_puts(" o="); serial_puthex64(idt_o);
                serial_puts(" n="); serial_puthex64(ti);
                serial_puts("\n");
                idt_o = ti;
            }
        }
        u64 isc = ist_canary_bad();
        if (isc != isc_last) {
            serial_puts("[isc] t="); serial_putint((int)sys_ticks);
            serial_puts(" bad="); serial_puthex64(isc);
            serial_puts("\n");
            isc_last = isc;
        }
    }
    /* v1.89.48 [ub]/[bg] 双探针：无账解牌追捕（r2233_4 判读——task 2
     * blocked 期间无任何 [wake]/[pw+]/[pwx] 却复活上台自标死，全库
     * 清牌路径全带打印，唯一无声路径=野写）。[ub]：blocked 1→0 而
     * wake_seq 没动 = 有人绕过唤醒机摘牌，打印槽号/wchan/双核现场；
     * [bg]：金丝雀 0xA5/0x5A 被啃 = blocked[] 邻区越界写现行。
     * 纯观察。已知窄窗：跨核 wake 恰落在读 blocked 与比 seq 之间
     * 可误报一次，对账时以有无后续 [wake] 复核。 */
    {
        static u8 blk_snap[MAX_TASKS];
        static u8 wseq_snap[MAX_TASKS];
        static u8 ub_n, bg_n;
        for (int i = 0; i < MAX_TASKS; i++) {
            if (blocked[i] && !blk_snap[i]) {
                blk_snap[i] = 1; wseq_snap[i] = wake_seq[i];
            } else if (!blocked[i] && blk_snap[i]) {
                blk_snap[i] = 0;
                if (wake_seq[i] == wseq_snap[i] && ub_n < 40) {
                    ub_n++;
                    serial_puts("[ub] i="); serial_putint(i);
                    serial_puts(" wc="); puts_sane(wchan[i]);
                    serial_puts(" c0="); serial_putint(cur_core[0]);
                    serial_puts(" c1="); serial_putint(cur_core[1]);
                    serial_puts(" t="); serial_putint((int)sys_ticks);
                    serial_puts("\n");
                }
            } else if (blocked[i]) wseq_snap[i] = wake_seq[i];
        }
        if (ub_n < 40 && bg_n < 4) {
            const u8 *lo = blk_guard_lo, *hi = blk_guard_hi;
            int bad = 0;
            for (int k = 0; k < 8; k++) { if (lo[k] != 0xA5) bad |= 1; if (hi[k] != 0x5A) bad |= 2; }
            if (bad) {
                bg_n++;
                serial_puts("[bg] m="); serial_putint(bad);
                serial_puts(" t="); serial_putint((int)sys_ticks);
                for (int k = 0; k < 8; k++) {
                    if (lo[k] != 0xA5) {   /* v1.89.48a：印首坏字节——0x00=清零误写，余=垃圾值家族 */
                        serial_puts(" lo["); serial_putint(k);
                        serial_puts("]="); serial_puthex64(lo[k]);
                        break;
                    }
                }
                for (int k = 0; k < 8; k++) {
                    if (hi[k] != 0x5A) {
                        serial_puts(" hi["); serial_putint(k);
                        serial_puts("]="); serial_puthex64(hi[k]);
                        break;
                    }
                }
                serial_puts("\n");
            }
        }
    }
    /* v1.63：AP 第一声闹钟——直接跳进自己的任务（heartbeat），
       hlt 循环的现场不要了（smp_ap_main 反正不回头） */
    if (core == 1 && !ap_entered) {
        ap_entered = 1;
        return tasks[cur].rsp;
    }
    /* v1.18：收尸所有跑完的任务（含当前的）——
       子进程 exit/被杀后变僵尸，调度槽要还回去；
       内核栈在收尸时经 proc_task_dead 归还堆。
       v1.63：只收自家核的任务（谁跑的谁收，别跨核抢尸）。 */
    for (int i = 0; i < MAX_TASKS; i++) {
        if (!dead[i] || tasks[i].core != core) continue;
        dead[i] = 0;
        /* v1.89.28 [reap]：收尸留痕——嫌疑②「task 3 被静默收尸」
         * 从此有账：停滞轮若见 [reap] i=3 即实锤，无 [reap] 而槽空
         * 则另有丢失机制。 */
        ptag("[rp] i=", i); serial_puts("\n");
        if (tasks[i].proc) {
            proc_task_dead(tasks[i].proc);
            tasks[i].proc = 0;
        }
        tasks[i].rsp = 0;
        tasks[i].name = 0;
        shstk_reset(i);           /* v1.64：收尸时把影子栈账本一并清了 */
        futex_q_purge_slot(i);    /* v1.89.47：收尸销 futex_q 挂号——陈旧条目
                                     会让同地址 WAKE 叫醒复用槽位的无辜任务
                                     （r122153 判读：futex_q 泄漏机制缺口） */
        blocked[i] = 0; wchan[i] = 0;   /* v1.69：状态账本一并清 */
        pending_wake[i] = 0;            /* v1.89.26：待领唤醒一并作废 */
    }
    int must_switch = (tasks[cur].rsp == 0);   /* 当前任务刚被收尸，必须换人 */
    /* v1.69：当前任务自己挂了阻塞牌（wait4/futex 睡着）——
     * 也必须换人，而且不受切换封锁拦（睡着的任务不打印，
     * 切走它才有人干活）。现场照常存进 tasks[cur].rsp，
     * 被叫醒后从这条中断现场原地恢复。 */
    int cur_blocked = (!must_switch && blocked[cur]);
    u64 *F = (u64 *)(rsp - 8);
    /* v1.89.21 [it] 自举轨迹采样探针已完成使命（pf 案 2026-12-10 定谳
     * = ld.so 自举序列跑第二遍），整块摘除让出 0x3D000 上限给 [hb]。
     * v1.89.25 [hb] 停滞族心跳采样：串口静默 ≥2s 后，每 2s 打一行
     * 当前任务号+被中断现场 RIP（仅用户态帧可读 RIP，内核态打 k 标记）。
     * 判据：rip 冻结 = 真死；rip 变化 = 慢循环。自打印不刷新静默账。 */
    {
        static u32 hb_last_beat = 0;
        static u32 hb_last_print = 0;
        static u8  hb_n = 0;
        if (g_serial_beat != hb_last_beat) {        /* 有真实串口输出：重置静默账 */
            hb_last_beat = g_serial_beat;
            hb_last_print = sys_ticks;
            hb_n = 0;
        } else if (core == 0 && sys_ticks - hb_last_print >= 200 && hb_n < 60) {
            hb_n++;
            hb_last_print = sys_ticks;
            serial_puts("[hb] t=");
            serial_putint((int)(sys_ticks / 100));
            serial_puts("s cur=");
            serial_putint(cur);
            serial_puts(" cs=");
            serial_putint(F[17]);
            serial_puts(" rip=");
            serial_puthex64(F[16]);
            serial_puts(blocked[cur] ? " blk\n" : " run\n");
            hb_last_beat = g_serial_beat;           /* 自己的输出不算活动 */
        }
        /* v1.89.84 [urip] 全任务用户 RIP 采样：glxtest 卡点定位（04:23 班）。
         * 02:23 班 r18986c + 本班 [sc] 探针实锤：glxtest exec 成功进用户态
         * 后零 syscall 整窗不退。本探针每 5s 扫一遍任务表，打印各挂进程
         * 任务的中断现场 RIP/CS（tasks[i].rsp 即最近一次切换保存的现场
         * 基址，F[16]=RIP/F[17]=CS 与 [hb] 同布局）——rip 冻结在旧地址=
         * 没进新程序；rip 在 ld.so 段（0x800000 段）游走=自举卡死；
         * rip 在 0x1002390 后=glxtest 本体在跑。 */
        if (core == 0 && (sys_ticks % 500) == 0) {
            for (int ui = 0; ui < MAX_TASKS; ui++) {
                if (!tasks[ui].proc || !tasks[ui].rsp) continue;
                u64 *UF = (u64 *)tasks[ui].rsp;
                struct proc *UP = (struct proc *)tasks[ui].proc;
                serial_puts("[urip] i=");
                serial_putint(ui);
                serial_puts(" pid=");
                serial_putint(UP->pid);
                serial_puts(" rip=");
                serial_puthex64(UF[16]);
                serial_puts(" cs=");
                serial_putint((int)UF[17]);
                /* v1.89.87：core/blocked 字段——查 42 醒后整窗不被调度
                 * 的原因（核亲和 tasks[0].core≠0？blocked 未清？） */
                serial_puts(" core=");
                serial_putint(tasks[ui].core);
                serial_puts(" b=");
                serial_putint(blocked[ui] ? 1 : 0);
                serial_puts("\n");
            }
        }
    }
    /* v1.89.29 [sk] 探针入场上量：[stv] 饥饿告警块暂时摘除让出
     * 0x3D000 硬能力空间（v1.89.21 摘 [it] 先例）。[stv] 与本轮
     * 栈污染调查正交，账本 last_run/starved_rep 保留可随时回植。 */
    if (!must_switch) {
        /* rsp 指向第 9 个寄存器槽；它下面 8 字节是 call sched_tick 的返回地址，
           正好充当包装器恢复时要跳过的槽位（与 build_frame 的 skip 槽对齐） */
        tasks[cur].rsp = rsp - 8;
        /* v1.18：用户态进程头上挂着致命信号？把中断帧改道进
           kill_trampoline（只改用户态帧，内核态帧走系统调用边界）
           v1.30：先看有没有装了 handler 的信号可投递——投出去
           就不用再查致命了（本轮已处理完） */
        if (tasks[cur].proc && F[17] == 0x33) {
            if (proc_deliver_user_timer(F))
                return tasks[cur].rsp;
            u64 kt = proc_fatal_trap(tasks[cur].proc);
            if (kt) {
                F[16] = (u64)kill_trampoline;  /* RIP */
                F[17] = 0x18;                  /* CS：内核段 */
                F[18] = 0x202;                 /* RFLAGS：开中断 */
                F[19] = kt;                    /* RSP：进程自己的内核栈 */
                F[20] = 0x10;                  /* SS */
                return tasks[cur].rsp;
            }
        }
    }
    if (hold_sched[core] && !must_switch && !cur_blocked)  /* 关键区：时间照走，但不换人（v1.69：睡着的当前任务例外，切走它才有人干活） */
        return tasks[cur].rsp;
    /* v1.0 加权轮转：优先级 = 连续占有的 tick 数，用完才换人
     * v1.69：阻塞的当前任务不烧时间片，直接进换人流程 */
    if (!must_switch && !cur_blocked && --slice_left[core] > 0)
        return tasks[cur].rsp;
    int prev = cur;
    int tries = 0;
    do {
        cur = (cur + 1) % MAX_TASKS;
        tries++;
    /* v1.69：排班跳过阻塞的任务——它们不占时间片，等叫醒
     * v1.89.46：补 dead 防线——r121635/r121945 审计批实锤死任务
     * （dead=1 未收尸窗口，如跨核收尸竞态）可被本循环选中上任，
     * 上台即自标死（[dm] self）+ 收尸殃及内核结构。死槽不得排班。 */
    } while ((tasks[cur].rsp == 0 || tasks[cur].core != core || blocked[cur] || dead[cur]) && tries <= MAX_TASKS);
    /* v1.89.28 [sch!]：选人循环收养非法槽位探针——tries 超限退出时
     * cur 停在最后一个被检查的槽位，可能 rsp=0/跨核/blocked，原逻辑
     * 照样上任。抓到即嫌疑①实锤。
     * v1.89.46：探针条件同步补 dead，防死槽静默上任无账。 */
    if (tasks[cur].rsp == 0 || tasks[cur].core != core || blocked[cur] || dead[cur]) {
        ptag("[sa] i=", cur); ptag(" b=", blocked[cur]); serial_puts("\n");
    }
    /* v1.89.49 [sp]：ghost pick 现场全状态——r2248_1 [dm] self i=2 n=user
     * 现行而 [ub] 探针无 1→0 变迁账，选人循环如何过 blocked 检查是核心
     * 未解。选中 2 号及以上槽位即打印选择瞬间 blocked/dead/wchan 原值，
     * 抓「blocked 仍=1 却被选中上台」的现行（对照 [ub]/[bg] 快照）。 */
    if (cur >= 2) {
        ptag("[sp] i=", cur);
        ptag(" b=", blocked[cur]);
        ptag(" d=", dead[cur]);
        ptag(" w=", wchan[cur]);
        serial_puts("\n");
    }
    cur_core[core] = cur;
    slice_left[core] = tasks[cur].prio;
    sched_note_runnable(cur);        /* v1.89.28：上任即销饥饿账 */
    /* v1.18：换人 = 换地址空间（CR3）+ 换 TLS（FS.base）+ 换内核栈
       v1.63：进程档案没变就不折腾——AP 上只有内核任务（proc=0），
       每 tick 都调 proc_switch_context 会跨核踩 BSP 正在用的
       curp/内核栈指针（proc.c 的全局是单核时代的账本） */
    if (tasks[prev].proc != tasks[cur].proc)
        proc_switch_context(tasks[prev].proc, tasks[cur].proc);
    /* v1.89.86 [fst] exec 后首调度拍：exec 成功（[ex] r=0）≠已调度
     * （04:23 班 [urip] 定谳 glxtest 用户态首拍从未出现）。任务首次
     * 被调度上台时打现场一拍并销账——rip 应为用户入口（如 glxtest
     * 0x1002390）；整窗无 [fst]=exec 后从未上台，sysret/CR3 路径查。 */
    if (tasks[cur].proc && ((struct proc *)tasks[cur].proc)->exec_fresh) {
        u64 *FF = (u64 *)tasks[cur].rsp;
        struct proc *FP = (struct proc *)tasks[cur].proc;
        ptag("[fst] pid=", FP->pid);
        ptag(" rip=", FF[16]);
        ptag(" cs=", (int)FF[17]);
        serial_puts("\n");
        FP->exec_fresh = 0;
    }
    FRAME_CHECK("resume", cur, (u64 *)tasks[cur].rsp);
    return tasks[cur].rsp;
}

/* BSP 的 PIT 时钟（向量 0x20，经 IOAPIC 直送）——timer_stub 调 */
u64 sched_tick(u64 rsp) {
    return do_sched_tick(0, rsp);
}

/* AP 的 LAPIC 本地定时器（向量 0x50）——ap_timer_stub 调 */
u64 ap_sched_tick(u64 rsp) {
    return do_sched_tick(1, rsp);
}

/* tasks 命令：报告所有任务的状态和现场位置（v1.63 加归属核） */
void sched_list(void) {
    SHSTK_ENTER();                /* v1.64：影子栈保护示范——真函数也插桩 */
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].rsp == 0) continue;
        int on0 = (cur_core[0] == i), on1 = (cur_core[1] == i);
        /* v1.69：显示阻塞状态和等待原因 */
        if (blocked[i])
            printf("task %d %s  prio %d  core %d  rsp=%x  BLOCKED(%s)\n", i,
                   tasks[i].name, tasks[i].prio, tasks[i].core, tasks[i].rsp,
                   wchan[i] ? wchan[i] : "?");
        else
            printf("task %d %s  prio %d  core %d  rsp=%x %s\n", i, tasks[i].name,
                   tasks[i].prio, tasks[i].core, tasks[i].rsp,
                   on0 ? "<BSP running>" : on1 ? "<AP running>" : "(ready)");
    }
    (void)SHSTK_RET();
}
