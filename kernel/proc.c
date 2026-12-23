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

/* v1.89.1：4→64——线程也占进程槽，4 个槽连火狐的第一波 pthread
   都不够（NPIPE 4→128 同款「资源池不够」系列第四案）。64 槽
   proc_table 约 200KB BSS（红线 5MB 内富余）；每槽内核栈 16KB +
   调度帧 4KB 按需 kmalloc，2MB 堆理论上限约百线程，够火狐起步。 */
#define NPROC_SLOTS     64
#define USER_COPY_BASE  0x3700000UL   /* v1.71：副本区 4MB（物理上低于 KASLR 下限） */
#define CHILD_PT_BASE   0x3600000UL   /* v1.71：子页表 5 页 + 影子 3 页 */
#define KSTACK_SIZE     16384u

/* ---- v1.89.7：exec-split 暂存区（arena）----
 * e26i 判读定案的根因：vfork 子 exec 分家时若照抄 build_child_cr3，
 * pd[3..25] 是恒等映射（物理=虚拟）——而父（firefox）就是主进程，
 * 它的代码/堆/ld.so 全住在同一批物理页上。子进程装载器清零整个
 * 用户区（elf.c USER_BASE~USER_TOP）再装新 ELF，等于把父进程的
 * 活内存从物理上抹掉——posix_spawn 返回后 firefox 跳进全零页
 * （e26i rip=0x1062BB8）；两个 spawn 并发时后者还会砸掉前者的
 * 栈副本（0x3B00000）和页表（0x3B10000）——e26g 的 envp=0xF2。
 * 修法：exec-split 子的整套页表建在 arena（内核顶 0x4600000 之上、
 * B 区 0x8000000 之下的空闲物理窗口），pd[3..25] 映射到私有
 * scratch（不拷内容——装载器反正要清区重装），栈 15 页私有副本。
 * 父子物理彻底分家。 */
#define EXEC_ARENA_BASE   0x4600000UL
#define EXEC_ARENA_TOP    0x8000000UL   /* B 区底 */
#define EXEC_SCRATCH_VA_LO 0x600000UL   /* scratch 覆盖 pd[3..15]（ld.so 0x800000、
                                           PIE 镜像 0x1000000、brk 都在区内） */
#define EXEC_SCRATCH_VA_HI 0x2000000UL
/* 每份布局：root 5 页 + KPTI 影子 3 页（cr3+0x5000 规则）+ cpt 24 页
 * （pd[3..26]）+ 栈副本 15 页 + scratch 26MB ≈ 26.2MB；窗口 58MB
 * 容得下两个并发 spawn，第三个 exec 报 -ENOMEM（子 _exit，父无恙）。
 * 全部子死光后下一份从头复用，串行 spawn 不泄漏。 */
#define EXEC_BLK_NEED (0x30000UL + (EXEC_SCRATCH_VA_HI - EXEC_SCRATCH_VA_LO))
static u64 exec_arena_next = EXEC_ARENA_BASE;
static int exec_split_alive = 0;

/* v1.89.50 [pdw]：最近一次 exec arena 的 pd 物理基址（VA==PA 恒等可达）。
 * r1302 判读交班——单 exec 在飞（alive=1 无回绕）仍崩，PD[32]（内核
 * 三张表）瞬态为 0 的写手另有其人；哨兵每 tick 读该页 PD[32]/PD[35]，
 * 值变即打印现场，把「pd 何时死」钉到 tick 级。0=尚无 exec arena。 */
u64 g_exec_pd = 0;
u64 g_exec_pml4 = 0;             /* v1.89.52 [pw4]：最新 arena PML4 基址 */
u64 g_exec_pdpt = 0;             /* v1.89.52 [pw4]：最新 arena PDPT 基址 */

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
int proc_cur_pid(void) { return curp ? (int)curp->pid : -1; }   /* v1.89.88：探针用当前 pid */

/* ---- v1.89.53 [csp]：curp 界内校验哨兵 ----
 * r1307 判读交班：r4 崩轮 #PF @ proc_signal_boundary+0x26，CR2=
 * 0x6274f68f 纯垃圾——主嫌=curp 被写坏后在此解引用（边界函数第一
 * 件事就是拿 curp 挑信号）。curp 合法值只有两种：0，或指向
 * proc_table 槽内且槽位在册。越界/死槽即打印现场，不拦不修，让
 * 原崩溃链继续走到原现场；同值同点只报一次，防串口刷屏。 */
static int curp_sane(struct proc *p) {
    if (!p) return 1;
    return (char *)p >= (char *)proc_table
        && (char *)p <  (char *)(proc_table + NPROC_SLOTS);
}
static void csp_check(const char *where) {
    static u64 last_val = 0xFFFFFFFFFFFFFFF0ULL;
    static const char *last_where = 0;
    /* v1.89.54 pointee 体检：指针界内+在册还不够——档案内容本体也
     * 可能被砸（r1315 后 [csp] 界内零命中，剩余假说之一）。pid 从
     * 42 起算、在册态只有 RUN/ZOMBIE，两项越界即档案被砸现行。 */
    if (curp_sane(curp) && (!curp || (curp->used &&
            curp->pid >= 42 && curp->pid <= 999999 &&
            (curp->state == P_RUN || curp->state == P_ZOMBIE)))) return;
    if ((u64)curp == last_val && where == last_where) return;
    last_val = (u64)curp; last_where = where;
    if (!curp_sane(curp))
        printf("[csp] curp=%llx OUT-OF-RANGE @%s\n", (u64)curp, where);
    else if (!curp->used)
        printf("[csp] curp=%llx DEAD-SLOT(pid=%d) @%s\n",
               (u64)curp, curp->pid, where);
    else
        printf("[csp] curp=%llx POINTEE-BAD(pid=%d state=%d) @%s\n",
               (u64)curp, curp->pid, curp->state, where);
}

/* ---- v1.89.54 [kn]：内核栈底金丝雀 ----
 * r1315 统一画像=坏栈 push 写穿：SP=0x3E00000=HEAP_BASE 恰是堆底
 * 第一块 kmalloc 内核栈的 base，栈底下方即只读段。每个进程内核栈
 * 建档时把栈底 64B 刷魔数印；时钟 tick 抽查（core0 每 32 tick）：
 * 印被啃=有写落到栈底（16KB 用满/下溢现行），打印 pid/字偏/现场值。
 * 主进程的 sysc_stack（linuxabi.c）建档时同刷，一并抽查。纯观察。 */
#define KN_MAGIC 0xA1B2C3D4E5F60718ULL
#define KN_WORDS 8
extern u64 kpti_sysc_stack_addr(void);   /* linuxabi.c：sysc_stack 基址 */
static u8 kn_n;
static void kn_report(int i, int pid, int k, u64 v) {
    kn_n++;
    serial_puts("[kn] i="); serial_putint(i);
    serial_puts(" pid="); serial_putint(pid);
    serial_puts(" w="); serial_putint(k);
    serial_puts(" v="); serial_puthex64(v);
    serial_puts(" t="); serial_putint((int)sys_ticks);
    serial_puts("\n");
}
void proc_kn_paint(struct proc *p) {
    if (!p->kstack_base) return;
    volatile u64 *lo = (volatile u64 *)p->kstack_base;
    for (int i = 0; i < KN_WORDS; i++) lo[i] = KN_MAGIC;
}
void proc_kn_audit(void) {
    if (kn_n >= 8) return;
    for (int i = 0; i < NPROC_SLOTS; i++) {
        struct proc *p = &proc_table[i];
        if (!p->used || !p->kstack_base) continue;
        volatile u64 *lo = (volatile u64 *)p->kstack_base;
        for (int k = 0; k < KN_WORDS; k++)
            if (lo[k] != KN_MAGIC) { kn_report(i, p, k, lo[k]); break; }
        if (kn_n >= 8) return;
    }
    volatile u64 *lo = (volatile u64 *)kpti_sysc_stack_addr();
    for (int k = 0; k < KN_WORDS; k++)
        if (lo[k] != KN_MAGIC) { kn_report(-1, 0, k, lo[k]); break; }
}

/* ---- v1.89.55 [fx] 崩场验尸 ----
 * r140954 终判：五代哨兵定时采样点全静默——破坏在最后采样与崩
 * 之间的盲窗，定时巡检对「写完立刻崩」的写手天然失明。本版把
 * 体检从定时巡检改到崩场：致命异常入口（pf_handler 停机路径、
 * exc_nest_dump 嵌套现行蓄意三重前）reset 前同步跑全套体检并
 * 打印现场——崩那一刻的 curp/档案、全部栈底魔数、arena 上层
 * 条目与 pd 关键项。纯观察不拦不修。 */
/* v1.89.62：直写十进制——静态缓冲替代 serial_putint 的栈上 buf[12]，
 * 风暴上下文里验尸打印全程零栈写（仅 call/ret 自身压栈）。 */
static void probe_putint(int v) {
    static char pbuf[12];
    int i = 0;
    unsigned u = (unsigned)v;
    if (v < 0) { probe_putc('-'); u = (unsigned)(-(long)v); }
    if (u == 0) { probe_putc('0'); return; }
    while (u) { pbuf[i++] = '0' + (char)(u % 10); u /= 10; }
    while (i) probe_putc(pbuf[--i]);
}

/* v1.89.63 X 拍再入闸：验尸进行中旗标。r18962a r5 实锤直写化后
 * 风暴仍在——循环单元 PD30286E→curp 行后回 P，即 E→F 段（serial
 * 链打印+指针解引用）中途再入 #PF→pf_handler→重进验尸=自饲闭环。
 * 闸法：autopsy 进场置 1、F 拍后清 0；pf 致命路径见旗标=1 不再
 * 重入，改直写 'X'+RIP+CR2 后停机——X 的 RIP 直接指认验尸内肇事
 * 指令，同时把 500 万轮风暴+17GB int 日志压成单发取证。 */
volatile u8 g_in_autopsy = 0;

/* ---- v1.91.7 内核栈坟场（延迟释放）----
 * r201027/r201815 定谳：fork 失败 L871/clone 失败 L969/task_dead 三条
 * 裸 kfree 与验尸读侧（tasks[] 槽位/寄存器快照已载入旧指针后的解引用）
 * 竞态，崩溃 rip=0x40111AF/0x401123E、cr2=0x3E54FA0。坟场案：三条
 * 释放路径不再真 kfree，统一摘指针后把栈丢进坟场（定容 64，满则
 * 退化 kfree 兜底）；验尸完整走完出口（F 拍后）一次性放坟真释放，
 * 堵住验尸窗口内栈被旁路回收复用的竞态窗。 */
#define KSTACK_GRAVEYARD_N 64
static void *g_kstack_graveyard[KSTACK_GRAVEYARD_N];
static int g_graveyard_n = 0;

void kstack_retire(void *base) {
    if (!base) return;
    if (g_graveyard_n < KSTACK_GRAVEYARD_N) {
        g_kstack_graveyard[g_graveyard_n++] = base;
    } else {
        kfree(base);   /* 坟场满：退化立即释放 */
    }
}

void kstack_graveyard_flush(void) {
    while (g_graveyard_n > 0) kfree(g_kstack_graveyard[--g_graveyard_n]);
}

void probe_xdump(u64 rip, u64 cr2) {
    /* v1.89.82 单字符脉冲：标签逐字符立即数直写（随指令流，无内存读
     * 可被 TCG 伪象改写），hex 半字节 probe_nib 现算直写——废 xbuf
     * 静态缓冲写读与 "X rip="/" cr2=" 字符串读，X 拍路径零 rodata 读。 */
    probe_putc('X'); probe_putc(' '); probe_putc('r'); probe_putc('i');
    probe_putc('p'); probe_putc('=');
    for (int i = 0; i < 16; i++)
        probe_nib((unsigned)((rip >> ((15 - i) * 4)) & 0xF));
    probe_putc(' '); probe_putc('c'); probe_putc('r'); probe_putc('2');
    probe_putc('=');
    for (int i = 0; i < 16; i++)
        probe_nib((unsigned)((cr2 >> ((15 - i) * 4)) & 0xF));
    probe_putc('\n');
}

/* v1.89.75 治本槽位：验尸首组打印与 [lit] 直读探针显式共用同一符号——
 * 74 系教训「探针槽位每版从符号表重取」的根治版：直读地址=打印将读
 * 地址由链接器统一填定，rodata 再移位也不会错位。sched.c [txt1] 经
 * kernel.h extern 同址直读（AP 视角对表）。 */
const char fx_t_lit[] = "[fx] t=";

/* v1.89.82 单字符脉冲发射器：终章判别定谳读伪象收敛在 probe_puts
 * 读→打印路径（TCG 翻译层），本版把验尸全链标签改逐字符 probe_putc
 * 立即数（随指令流，无内存读可被改写），hex 半字节 probe_nib 现算
 * 直写（废 "0123456789ABCDEF" 查表读与 xb/ob 静态缓冲写读）——风暴
 * 路径零 rodata 读、零栈写；标签文本逐字节不变，串口对表格式兼容。
 * [pre]/[pst] 夹读的洪流复现线 probe_puts(fx_t_lit) 同改脉冲，改后
 * 该位变「脉冲 vs 字节读」A/B 对照（洪流机理已定谳归档）。 */
void probe_nib(unsigned v) {    /* 非 static：vm.c [pfb] 共用（kernel.h 声明） */
    probe_putc((u64)(unsigned char)(v < 10 ? '0' + (int)v : 'A' + (int)v - 10));
}

/* v1.89.87 [xs]：user.asm 退出路径劫持现行抓拍（06:23 班收窄 .exit_path/
 * exit_to_shell 两处无 is_main 守卫，glxtest pid=45 被劫持替 shell 跑桌面）。
 * which=1 → .exit_path，which=2 → exit_to_shell；打 curp 身份对账：
 * 若 pid=45 走到这两处，即劫持入口现行实锤。 */
void probe_xs_hit(int which) {
    struct proc *p = curp;
    serial_puts("[xs] w=");
    serial_putint(which);
    if (p) {
        serial_puts(" pid=");
        serial_putint(p->pid);
        serial_puts(" main=");
        serial_putint(p->is_main);
    } else {
        serial_puts(" curp=0");
    }
    serial_puts("\n");
}
static void tag_fx_t(void) {            /* "[fx] t=" */
    probe_putc('['); probe_putc('f'); probe_putc('x'); probe_putc(']');
    probe_putc(' '); probe_putc('t'); probe_putc('=');
}
static void tag_fx_txt(char sfx) {      /* "[fx] txt" + sfx(可 0) + "=" */
    probe_putc('['); probe_putc('f'); probe_putc('x'); probe_putc(']');
    probe_putc(' '); probe_putc('t'); probe_putc('x'); probe_putc('t');
    if (sfx) probe_putc((u64)(unsigned char)sfx);
    probe_putc('=');
}
static void tag_litb(void) {            /* "[litb] " */
    probe_putc('['); probe_putc('l'); probe_putc('i'); probe_putc('t');
    probe_putc('b'); probe_putc(']'); probe_putc(' ');
}
static void tag_lit(void) {             /* "[fx] lit=" */
    probe_putc('['); probe_putc('f'); probe_putc('x'); probe_putc(']');
    probe_putc(' '); probe_putc('l'); probe_putc('i'); probe_putc('t'); probe_putc('=');
}
static void tag_sl2(void) {             /* "/2=" */
    probe_putc('/'); probe_putc('2'); probe_putc('=');
}
static void tag_dmp(char sfx) {         /* "[dmp" + sfx(可 0) + "] " */
    probe_putc('['); probe_putc('d'); probe_putc('m'); probe_putc('p');
    if (sfx) probe_putc((u64)(unsigned char)sfx);
    probe_putc(']'); probe_putc(' ');
}
static void tag_m(int i) {              /* "[m" + digit + "] " */
    probe_putc('['); probe_putc('m'); probe_putc((u64)(unsigned char)('0' + i));
    probe_putc(']'); probe_putc(' ');
}
static void tag_pre(void) {             /* "[pre] " */
    probe_putc('['); probe_putc('p'); probe_putc('r'); probe_putc('e');
    probe_putc(']'); probe_putc(' ');
}
static void tag_pst(void) {             /* " [pst] " */
    probe_putc(' '); probe_putc('['); probe_putc('p'); probe_putc('s');
    probe_putc('t'); probe_putc(']'); probe_putc(' ');
}

/* v1.89.76 ②BSP 触发 AP 同步拍：BSP 验尸窗口内置旗，AP 调度循环见旗
 * 即连读同址打首/末值——把 AP 拍点从固定 4 tick 拉到窗口边（75 系终判：
 * 脏窗口微秒级 vs 拍点 4 tick，命中概率趋零，[txt1] 全批零打印）。 */
volatile unsigned int ap_shot_req;

void proc_autopsy(void) {
    g_in_autopsy = 1;   /* v1.89.63：再入闸落闸（F 拍后抬闸） */
    probe_putc('D');    /* v1.89.61：入口拍（D 有 E 无=劫持在首组打印链内） */
    /* v1.89.71：验尸入口金丝雀即时采样——r18970a 判读实锤洪流=验尸
     * 首句 probe_puts("[fx] t=") 吃进被污染字面量（D 后 E 永缺，洪流=
     * 纯 7 字节周期 "=[T%sru"，内核/盘镜像均无源区）。定时金丝雀在
     * 风暴时随 BSP 钉死停摆，污染瞬间永远落在盲窗；改在验尸进场时
     * 同步采三页 64 位和直打进验尸流，直接回答「验尸进场时文本/
     * rodata 是否已被污染、污染在哪页」。和值高低各半打十进制。 */
    /* v1.89.75 双采样夹打印+直读二读（r18974a 终判设计四件套①③）：
     * 读路径分裂现场=「求和读净→字符串读垃圾→稍后读净」微秒窗。
     * 采样 A → 打印 → 采样 B 夹住打印动作本身；[lit] 直读后立即二读
     * 同址（双读一致性）；洪流首印后再采样 C——三分窗：A 净+B 垃圾=
     * 窗在打印前；A/B 净+lit 垃圾=打印路径读分裂；lit 垃圾+lit2 净=
     * 单发瞬读；C 垃圾=窗口持续。 */
    {
        volatile u64 *tp0 = (volatile u64 *)0x4003000UL;
        volatile u64 *tp1 = (volatile u64 *)0x4004000UL;
        volatile u64 *tp2 = (volatile u64 *)0x4027000UL;
        volatile u64 *tp3 = (volatile u64 *)0x4005000UL; /* v1.89.73：probe_puts 代码页 */
        u64 sa[4], sb[4], sc[4];
        for (int k = 0; k < 512; k++) { sa[0]+=tp0[k]; sa[1]+=tp1[k]; sa[2]+=tp2[k]; sa[3]+=tp3[k]; }
        tag_fx_txt(0);  /* v1.89.82 脉冲 "[fx] txt=" */
        probe_putint((int)(sa[0] >> 32)); probe_putc('/'); probe_putint((int)sa[0]);
        probe_putc('|');
        probe_putint((int)(sa[1] >> 32)); probe_putc('/'); probe_putint((int)sa[1]);
        probe_putc('|');
        probe_putint((int)(sa[2] >> 32)); probe_putc('/'); probe_putint((int)sa[2]);
        probe_putc('|');
        probe_putint((int)(sa[3] >> 32)); probe_putc('/'); probe_putint((int)sa[3]);
        probe_putc('\n');
        for (int k = 0; k < 512; k++) { sb[0]+=tp0[k]; sb[1]+=tp1[k]; sb[2]+=tp2[k]; sb[3]+=tp3[k]; }
        tag_fx_txt('2');    /* v1.89.82 脉冲 "[fx] txt2=" */
        probe_putint((int)(sb[0] >> 32)); probe_putc('/'); probe_putint((int)sb[0]);
        probe_putc('|');
        probe_putint((int)(sb[1] >> 32)); probe_putc('/'); probe_putint((int)sb[1]);
        probe_putc('|');
        probe_putint((int)(sb[2] >> 32)); probe_putc('/'); probe_putint((int)sb[2]);
        probe_putc('|');
        probe_putint((int)(sb[3] >> 32)); probe_putc('/'); probe_putint((int)sb[3]);
        probe_putc('\n');
    }
    /* v1.89.77 ①[litb]：[lit] 原位的字节循环读——76 系终判三读路径
     * 三结果（u64 直读脏/字节 dump 净/probe_puts 洪流），本版把「读法
     * 变量」与「位置/时刻变量」分离：litb 与 lit 同址相邻语句，litb
     * 脏=位置/时刻因素；litb 净+lit 脏=u64 load 读法因素实锤。 */
    {
        volatile const unsigned char *lbp = (volatile const unsigned char *)(u64)fx_t_lit;
        fbuf_put(0x4C, fx_t_lit, 16);   /* v1.89.79 [fbuf] 验尸中拍 'L'：与 [litb] 同点内存留档 */
        tag_litb();     /* v1.89.82 脉冲 "[litb] " */
        for (int i = 0; i < 16; i++) {
            unsigned v = lbp[i];
            probe_nib(v >> 4);  /* v1.89.82 现算直写，废查表读 */
            probe_nib(v & 0xF);
            probe_putc('.');    /* v1.89.78 防混：伪象窗内 "5B.5B." 可与洪流原始 0x5B 字节流区分 */
        }
        probe_putc('\n');
    }
    /* v1.89.75 [lit] 直读改共用符号 fx_t_lit（治本槽位，见文件头注释）+
     * 直读后立即二读同址（四件套③双读一致性检验）。 */
    {
        volatile u64 *lp = (volatile u64 *)(u64)fx_t_lit;
        u64 l0 = lp[0], l1 = lp[1];
        u64 m0 = lp[0], m1 = lp[1];
        tag_lit();      /* v1.89.82 脉冲 "[fx] lit="，废 xb 静态缓冲写读 */
        for (int i = 0; i < 16; i++)
            probe_nib((unsigned)((l0 >> ((15 - i) * 4)) & 0xF));
        for (int i = 0; i < 16; i++)
            probe_nib((unsigned)((l1 >> ((15 - i) * 4)) & 0xF));
        tag_sl2();      /* v1.89.82 脉冲 "/2=" */
        for (int i = 0; i < 16; i++)
            probe_nib((unsigned)((m0 >> ((15 - i) * 4)) & 0xF));
        for (int i = 0; i < 16; i++)
            probe_nib((unsigned)((m1 >> ((15 - i) * 4)) & 0xF));
        probe_putc('\n');
    }
    /* v1.89.76 ①窗口内 dump：fx_t_lit 起始 32 字节原始 hex——求和只能看
     * 「变了又复原」，垃圾内容直接可读才能与镜像/rodata/旧版比对定源
     * （75 系终判：脏值=确定性数据，跨开机逐位复现）。 */
    {
        volatile const unsigned char *bp = (volatile const unsigned char *)(u64)fx_t_lit;
        tag_dmp(0);     /* v1.89.82 脉冲 "[dmp] " */
        for (int i = 0; i < 32; i++) {
            unsigned v = bp[i];
            probe_nib(v >> 4);  /* v1.89.82 现算直写，废查表读 */
            probe_nib(v & 0xF);
        }
        probe_putc('\n');
    }
    /* v1.89.77 ③[map] 错峰打印：76 系两批 [map] 整行被洪流吞（仅存
     * #0 一条）——改五偏移各占一行独立前缀 [m0]~[m4]，每行同值读两
     * 遍（v/v2）自校验，行间不连排降低同吞概率。 */
    {
        volatile const u64 *mp = (volatile const u64 *)(u64)fx_t_lit;
        static const unsigned long offs[5] = {0, 0x40, 0x80, 0x200, 0x800};
        for (int i = 0; i < 5; i++) {
            u64 v = *(volatile const u64 *)((const char *)mp + offs[i]);
            u64 v2 = *(volatile const u64 *)((const char *)mp + offs[i]);
            tag_m(i);       /* v1.89.82 脉冲 "[m"+digit+"] "，废 pfx 栈缓冲 */
            for (int j = 0; j < 16; j++)
                probe_nib((unsigned)((v >> ((15 - j) * 4)) & 0xF));
            probe_putc('/');    /* v1.89.78 防混：v/v2 间与字节间加分隔 */
            probe_putc('.');
            for (int j = 0; j < 16; j++)
                probe_nib((unsigned)((v2 >> ((15 - j) * 4)) & 0xF));
            probe_putc('\n');
        }
    }
    /* v1.89.76 ②置 AP 同步拍旗：洪流首印前一刻置位，AP 见旗即拍
     * （AP 侧 sched.c [aps]，拍完自清；AP 迟到拍=窗口后净值亦有对表价值）。 */
    ap_shot_req = 1u;
    /* v1.89.62：首组打印直写化——r18961a r3 劫持点在 serial 链内
     * （D 后 E 前），serial_putint 的 buf[12] 与整链 call 压栈都是
     * 风暴上下文的栈接触点；改走 probe_puts/probe_putint（静态缓冲，
     * 不碰栈不经 serial 链）。D→E 打通=serial 链涉案实锤。 */
    /* v1.89.77 ②夹读洪流：probe_puts(fx_t_lit) 内部是字节循环读（与
     * [dmp] 同读法）却在 76 系洪流打出 0x5B×96——前后各插一组字节循
     * 环读 [pre]/[pst] 夹住洪流读法本身：pre 脏=洪流前已分裂；pre 净
     * +洪流脏+pst 净=洪流执行中单发瞬态；pst 脏=窗口延到打印后。 */
    {
        volatile const unsigned char *bp = (volatile const unsigned char *)(u64)fx_t_lit;
        tag_pre();      /* v1.89.82 脉冲 "[pre] " */
        for (int i = 0; i < 16; i++) {
            unsigned v = bp[i];
            probe_nib(v >> 4);  /* v1.89.82 现算直写，废查表读 */
            probe_nib(v & 0xF);
            probe_putc('.');    /* v1.89.78 防混格式，同 [litb] */
        }
        probe_putc('\n');
    }
    tag_fx_t();     /* v1.89.82 脉冲 "[fx] t="（原 probe_puts(fx_t_lit) 洪流复现线改脉冲，[pre]/[pst] 夹读变 A/B 对照） */
    probe_putint((int)sys_ticks);
    {
        volatile const unsigned char *bp = (volatile const unsigned char *)(u64)fx_t_lit;
        tag_pst();      /* v1.89.82 脉冲 " [pst] " */
        for (int i = 0; i < 16; i++) {
            unsigned v = bp[i];
            probe_nib(v >> 4);  /* v1.89.82 现算直写，废查表读 */
            probe_nib(v & 0xF);
            probe_putc('.');    /* v1.89.78 防混格式，同 [litb] */
        }
    }
    probe_putc('E');    /* v1.89.61：首组打印返回拍 */
    /* v1.89.75 四件套①后采样 C：洪流首印后立即重采四页——若打印后
     * 采样即垃圾=污染窗持续；净=打印窗口内单发瞬态。 */
    {
        volatile u64 *tp0 = (volatile u64 *)0x4003000UL;
        volatile u64 *tp1 = (volatile u64 *)0x4004000UL;
        volatile u64 *tp2 = (volatile u64 *)0x4027000UL;
        volatile u64 *tp3 = (volatile u64 *)0x4005000UL;
        u64 sc[4] = {0,0,0,0};
        for (int k = 0; k < 512; k++) { sc[0]+=tp0[k]; sc[1]+=tp1[k]; sc[2]+=tp2[k]; sc[3]+=tp3[k]; }
        tag_fx_txt('3');    /* v1.89.82 脉冲 "[fx] txt3=" */
        probe_putint((int)(sc[0] >> 32)); probe_putc('/'); probe_putint((int)sc[0]);
        probe_putc('|');
        probe_putint((int)(sc[1] >> 32)); probe_putc('/'); probe_putint((int)sc[1]);
        probe_putc('|');
        probe_putint((int)(sc[2] >> 32)); probe_putc('/'); probe_putint((int)sc[2]);
        probe_putc('|');
        probe_putint((int)(sc[3] >> 32)); probe_putc('/'); probe_putint((int)sc[3]);
        probe_putc('\n');
    }
    /* v1.89.76 ①对照 dump2：窗口外（C 采样后）同址 32 字节——与 [dmp]
     * 逐字节对表：dmp 脏+dmp2 净=窗口内瞬态内容被抓住（定源素材）；
     * 两者同=窗口持续或 dmp 本就净。 */
    {
        volatile const unsigned char *bp = (volatile const unsigned char *)(u64)fx_t_lit;
        tag_dmp('2');   /* v1.89.82 脉冲 "[dmp2] " */
        for (int i = 0; i < 32; i++) {
            unsigned v = bp[i];
            probe_nib(v >> 4);  /* v1.89.82 现算直写，废查表读 */
            probe_nib(v & 0xF);
        }
        probe_putc('\n');
    }
    serial_puts(" curp="); serial_puthex64((u64)curp);
    if (!curp_sane(curp)) serial_puts(" CURP-RANGE-BAD");
    else if (curp && !(curp->used && curp->pid >= 42 &&
            curp->pid <= 999999 &&
            (curp->state == P_RUN || curp->state == P_ZOMBIE)))
        serial_puts(" POINTEE-BAD");
    serial_puts("\n");
    for (int i = 0; i < NPROC_SLOTS; i++) {
        struct proc *p = &proc_table[i];
        if (!p->used || !p->kstack_base) continue;
        volatile u64 *lo = (volatile u64 *)p->kstack_base;
        for (int k = 0; k < KN_WORDS; k++)
            if (lo[k] != KN_MAGIC) {
                serial_puts("[fx] kn pid="); serial_putint(p->pid);
                serial_puts(" w="); serial_putint(k);
                serial_puts(" v="); serial_puthex64(lo[k]);
                serial_puts("\n");
                break;
            }
    }
    {
        volatile u64 *lo = (volatile u64 *)kpti_sysc_stack_addr();
        for (int k = 0; k < KN_WORDS; k++)
            if (lo[k] != KN_MAGIC) {
                serial_puts("[fx] kn sysc w="); serial_putint(k);
                serial_puts(" v="); serial_puthex64(lo[k]);
                serial_puts("\n");
                break;
            }
    }
    if (g_exec_pml4) {
        serial_puts("[fx] pml4="); serial_puthex64(g_exec_pml4);
        serial_puts(" e0="); serial_puthex64(((volatile u64 *)g_exec_pml4)[0]);
        if (g_exec_pdpt) {
            serial_puts(" d0="); serial_puthex64(((volatile u64 *)g_exec_pdpt)[0]);
        }
        if (g_exec_pd) {
            serial_puts(" pd32="); serial_puthex64(((volatile u64 *)g_exec_pd)[32]);
            serial_puts(" pd35="); serial_puthex64(((volatile u64 *)g_exec_pd)[35]);
        }
        serial_puts("\n");
    }
    probe_putc('F');    /* v1.89.61：验尸完成拍 */
    g_in_autopsy = 0;   /* v1.89.63：完整走完才抬闸，中途被炸=闸保持落 */
    kstack_graveyard_flush();   /* v1.91.7：验尸出口统一放坟，真释放 */
}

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
    p->vfork_waiter = -1;        /* v1.89.3：主进程不欠 vfork 债 */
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
    csp_check("sw");             /* v1.89.53 [csp]：切换落座后查账 */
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
    /* v1.71：内核挪到 0x4000000，三张 supervisor-only 细页表共享
       v1.89.58：PT 区挪 0x43000/0x44000/0x44000（给内核装载让路） */
    PD[32] = 0x42000UL | 0x003;
    PD[33] = 0x43000UL | 0x003;                      /* 内核 0x4200000~0x4400000 */
    PD[34] = 0x44000UL | 0x003;                      /* 内核 0x4400000~0x4600000 */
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
    /* v1.89.7：exec arena 恒等窗口与主空间对齐（PD[35..63]）——
     * 内核在 fork 子空间也可能要摸 arena，别让两边视图不一致。 */
    for (int i = 35; i < 64; i++)
        PD[i] = ((u64)i * 0x200000UL) | 0x083;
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
    /* v1.89.9 修复：B 区细页表池窗口（0x3F000000，pd[504..511]）照抄
     * 主空间——同 build_exec_cr3 处的注释。子空间摸 ub_pt_obtain
     * 返回的池表 VA 不能再靠漏挂的 stage2 恒等大页。 */
    {
        u64 *par = (u64 *)0x3000UL;
        for (u64 i = UB_PTPOOL >> 21; i < 512; i++)
            PD[i] = par[i];
    }
    return pml4;
}

/* ---- v1.89.7：exec-split 专用子页表（建在 arena，物理与父彻底分家）----
 * 与 build_child_cr3 的差别：
 *   1. 根表/影子/cpt/栈副本全部领自 arena，不再固定占 0x3600000/
 *      0x3B00000/0x3B10000——两个 spawn 并发不再互砸；
 *   2. pd[3..25] 不抄父的恒等映射，改指私有 scratch（内容不拷，
 *      装载器清区重装；父内存从此与子装载写不着一个物理页）；
 *   3. pd[26] 栈 15 页指 arena 私有副本（内容不拷，linux_stack_init
 *      会重建整个栈）；
 *   4. pd[35..63] 恒等窗口照挂——内核要经它摸 arena 里的页表。
 * 返回 0 = arena 枯竭（-ENOMEM），调用方让 execve 失败即可。 */
static u64 build_exec_cr3(void) {
    if (exec_split_alive == 0)                     /* 全死光：串行 spawn 复用 */
        exec_arena_next = EXEC_ARENA_BASE;
    if (exec_arena_next + EXEC_BLK_NEED > EXEC_ARENA_TOP) return 0;
    u64 A = exec_arena_next;
    exec_arena_next += EXEC_BLK_NEED;
    /* v1.89.49：领块即登记（在册占用数语义）——回绕判据从此覆盖
     * 整个装载窗口，并发 exec 不再误判「全死光」而回绕清零。 */
    exec_split_alive++;
    serial_puts("[xa] a="); serial_puthex64(A);
    serial_puts(" alive="); serial_putint(exec_split_alive); serial_puts("\n");

    u64 pml4 = A, pdpt = A + 0x1000, pd = A + 0x2000;
    u64 pt1 = A + 0x3000, pt2 = A + 0x4000;
    u64 cpt = A + 0x8000;                          /* 24 页：pd[3..25] + pt26 */
    u64 stk = A + 0x20000;                         /* 15 页栈副本 */
    u64 scratch = A + 0x30000;
    for (u64 base = A; base < A + 0x20000; base += 0x1000)
        for (int j = 0; j < 512; j++) ((u64 *)base)[j] = 0;

    ((u64 *)pml4)[0] = pdpt | 0x007;
    ((u64 *)pdpt)[0] = pd | 0x007;
    ((u64 *)pdpt)[3] = ((u64 *)0x2000UL)[3];       /* 网卡 MMIO 段照抄主目录 */
    u64 *PD = (u64 *)pd;
    PD[0] = 0x83UL;                                /* 低 2MB 恒等大页 */
    PD[32] = 0x42000UL | 0x003;                    /* 内核三张表，同 build_child_cr3（v1.89.58 挪址） */
    PD[33] = 0x43000UL | 0x003;
    PD[34] = 0x44000UL | 0x003;
    PD[1] = pt1 | 0x007;
    PD[2] = pt2 | 0x007;
    PD[31] = ((u64 *)0x3000UL)[31];                /* 内核堆共享 */
    PD[27] = ((u64 *)0x3000UL)[27];                /* stage2 恒等大页（摸副本区/子表） */
    PD[28] = ((u64 *)0x3000UL)[28];
    PD[29] = ((u64 *)0x3000UL)[29];
    /* arena 恒等窗口：内核在子空间也要摸得到自己的页表/栈副本 */
    for (int i = 35; i < 64; i++)
        PD[i] = ((u64)i * 0x200000UL) | 0x083;
    /* pt1/pt2 → 副本区（vm_user_reset 会重置成这个布局，装载器清 4MB 用） */
    u64 *pu1 = (u64 *)0x100000UL, *pu2 = (u64 *)0x101000UL;
    for (int i = 0; i < 512; i++) {
        ((u64 *)pt1)[i] = (USER_COPY_BASE + (u64)i * 0x1000) |
                          (pu1[i] & 0x8000000000000FFFUL);
        ((u64 *)pt2)[i] = (USER_COPY_BASE + 0x200000UL + (u64)i * 0x1000) |
                          (pu2[i] & 0x8000000000000FFFUL);
    }
    /* pd[3..25] → 私有 scratch（VA→arena，偏移平移；区外不映射） */
    for (int t = 3; t <= 25; t++) {
        u64 *pt = (u64 *)(cpt + (u64)(t - 3) * 0x1000);
        u64 va_base = (u64)t * 0x200000UL;
        for (int j = 0; j < 512; j++) {
            u64 va = va_base + (u64)j * 0x1000;
            if (va >= EXEC_SCRATCH_VA_LO && va < EXEC_SCRATCH_VA_HI)
                pt[j] = (scratch + (va - EXEC_SCRATCH_VA_LO)) | UPT_DEFAULT;
        }
        PD[t] = (u64)pt | 0x007;
    }
    /* pd[26] 栈：15 页私有副本，权限默认（可写禁执行），内容不拷 */
    u64 *pt26 = (u64 *)(cpt + 23 * 0x1000);
    for (int k = 0; k < 15; k++) {
        u64 sva = 0x35F0000UL + (u64)k * 0x1000;
        int idx = (int)((sva >> 12) & 0x1FF);
        pt26[idx] = (stk + (u64)k * 0x1000) | UPT_DEFAULT;
    }
    PD[26] = (u64)pt26 | 0x007;
    /* B 区页目录项照抄父（M5 已知限制同 build_child_cr3） */
    {
        u64 ubhi = vm_region_b_hi();
        if (ubhi) {
            u64 *par = (u64 *)0x3000UL;
            for (u64 i = 0x8000000UL >> 21; i < (ubhi >> 21); i++)
                PD[i] = par[i];
        }
    }
    /* v1.89.9 修复：B 区细页表池窗口（0x3F000000，pd[504..511]）照抄
     * 主空间——stage2 铺的 1GB 恒等大页只有主空间全量挂着，子空间
     * 挑目录项时把池窗口漏了。ub_pt_obtain 返回的池表 VA 靠它可达：
     * e26m 实测 glxtest exec 成功后 vfork 子栈区间（主空间分裂过的
     * 细页表指针被原样抄进子目录）一碰就 vm_user_reset_range+0x57
     * 读池表 #PF（rip=0x4020e94），随后 pf_handler+0x3b5 风暴。
     * build_child_cr3 同修。 */
    {
        u64 *par = (u64 *)0x3000UL;
        for (u64 i = UB_PTPOOL >> 21; i < 512; i++)
            PD[i] = par[i];
    }
    g_exec_pd = pd;                /* v1.89.50 [pdw]：哨兵盯最新 arena pd */
    g_exec_pml4 = pml4;            /* v1.89.52 [pw4]：上层哨兵盯 PML4[0]/PDPTE[0] */
    g_exec_pdpt = pdpt;
    return pml4;
}

/* exec-split 子退场：归还 arena 名额（块本身等全死光后整段复用）。
 * v1.89.49：alive 已改「在册占用数」——领块即 ++（build_exec_cr3），
 * 退场 --，装载窗口内失败也走本路径统一归还，不泄漏。 */
void proc_exec_split_dead(struct proc *p) {
    if (p->is_exec_split) {
        p->is_exec_split = 0;
        if (exec_split_alive > 0) exec_split_alive--;
        serial_puts("[xd] alive="); serial_putint(exec_split_alive); serial_puts("\n");
    }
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
    proc_kn_paint(p);            /* v1.89.54 [kn]：栈底刷印（fork 路径） */
    p->fs_base = rdmsr(MSR_FS_BASE);                 /* TLS 原样继承 */
    p->exit_code = 0; p->killed_sig = 0; p->pending_sig = 0;
    p->vfork_waiter = -1;        /* v1.89.3：fork 出的进程不欠 vfork 债 */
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
        { void *dead = p->kstack_base; p->kstack_base = 0; p->used = 0;   /* v1.91.7：先摘指针再进坟场 */
          kstack_retire(dead); }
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
#define CLONE_VFORK   0x00004000UL
#define CLONE_SETTLS  0x00080000UL
#define CLONE_PARENT_SETTID 0x00100000UL
#define CLONE_CHILD_CLEARTID 0x00200000UL

long proc_do_clone(u64 flags, u64 newsp, u64 ptidp, u64 ctidp, u64 tls, u64 *frame) {
    struct proc *cp = curp;
    if (!cp) return (long)-1;
    if (!(flags & CLONE_VM)) return proc_do_fork(frame);   /* 无 VM 共享 = 照 fork 办 */
    /* v1.89.3：CLONE_VFORK（glibc posix_spawn 走 clone(CLONE_VM|
     * CLONE_VFORK|SIGCHLD)）——子按「进程」建档（is_thread=0，自己
     * 当组长，退场走 zombie+收尸路径），但地址空间与父共享（vfork
     * 语义）；父挂起直到子 execve 成功或退场。以前没这分支，vfork
     * 子被当线程建、父也不挂起，posix_spawn 的同步全乱套（火狐
     * 静默退场断点）。 */
    int is_vfork = (flags & CLONE_VFORK) != 0;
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
    /* v1.89.3：vfork 子按进程建档（真 Linux 里它是独立进程，只是
     * 借用父地址空间直到 exec）；普通 clone = 线程。 */
    p->is_thread = is_vfork ? 0 : 1;
    p->tgid = is_vfork ? p->pid : (cp->is_main ? cp->pid : cp->tgid);   /* 线程组长 = 主进程 42 */
    p->vfork_waiter = -1;
    p->cr3 = cp->cr3;                                      /* 地址空间原样共享 */
    p->cr3_user = cp->cr3_user;
    p->kstack_top = (u64)p->kstack_base + KSTACK_SIZE;
    proc_kn_paint(p);            /* v1.89.54 [kn]：栈底刷印（clone 路径） */
    p->fs_base = (flags & CLONE_SETTLS) ? tls : cp->fs_base;
    p->child_tidptr = (flags & CLONE_CHILD_CLEARTID) ? ctidp : 0;
    /* v1.89.91 [ctid] 探针：tid 清零闹钟登记——对账 join 等待者
     * （[fw] u=addr）欠哪条线程的退场，r18999a 44 悬案专用 */
    if (p->child_tidptr) {
        /* 紧凑版：[ctid]p<pid> t<ctid> f<建档fs_base>——崩场 [tls]c
         * 与 f 对不上 = 档案中途被人改写。 */
        serial_puts("[ctid]p"); serial_putint(p->pid);
        serial_putc_s('t'); serial_puthex64(p->child_tidptr);
        serial_putc_s('f'); serial_puthex64(p->fs_base);
        serial_puts("\n");
    }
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

    if (flags & CLONE_PARENT_SETTID && ptidp) {
        *(u32 *)ptidp = (u32)p->pid;                       /* glibc 的 tid 就靠这个 */
    }

    /* 15 寄存器现场照抄父的，rax 清 0（clone 在子线程里返回 0），
     * child_trampoline 弹完直接 sysret 回 glibc clone.S 的子路径 */
    u64 *f = (u64 *)(p->kstack_top - 15 * 8);
    for (int i = 0; i < 15; i++) f[i] = frame[i];
    f[12] = 0;                                             /* rax = 0 */
    p->ursp = newsp ? newsp : cp->ursp;

    int slot = sched_add_task(p, (u64)f, (void (*)(void))child_trampoline, "thread");
    if (slot < 0) {
        { void *dead = p->kstack_base; p->kstack_base = 0; p->used = 0;   /* v1.91.7：先摘指针再进坟场 */
          kstack_retire(dead); }
        return (long)-11;
    }
    /* v1.89.3：vfork 语义收尾——父挂起到子 execve 成功或退场。
     * 唤醒方：proc_do_exec 成功尾部（exec 完成，子已换映像）或
     * 子退场路径的 wake_parent_of（变僵尸时按 parent_pid 找到父
     * 档案叫醒）。等待者槽位在子入队【前】登记（子可能一上 CPU
     * 就 exec 完，晚了就丢唤醒）；进循环先查条件再挂起，同样防
     * 丢唤醒。 */
    if (is_vfork) {
        p->vfork_waiter = sched_cur_task();
        serial_puts("[vfp] b="); serial_putint(p->pid); serial_puts("\n");
        for (;;) {
            if (p->vfork_waiter < 0) break;            /* exec 成功放行 */
            if (p->state == P_ZOMBIE) break;           /* 子退场（exec 失败 _exit 等） */
            sched_block("vfork");
            asm volatile("sti");
            asm volatile("hlt");
            struct proc *pp = (struct proc *)proc_cur();
            if (pp && pp->pending_sig) break;          /* 有信号：放行，别饿死在等上 */
        }
        serial_puts("[vfp] w="); serial_putint(p->pid); serial_puts("\n");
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
        /* v1.89.2：线程退场留串口痕（火狐静默退场排查） */
        serial_puts("[ex] t="); serial_putint(p->pid);
        serial_puts(" code="); serial_putint(code); serial_puts("\n");
        proc_robust_release(p);              /* v1.75：先清算锁着没放的 futex */
        if (p->child_tidptr) {
            *(u32 *)p->child_tidptr = 0;                   /* join 的闹钟 */
            serial_puts("[ctix]p"); serial_putint(p->pid);
            serial_putc_s('t'); serial_puthex64(p->child_tidptr);
            serial_puts("\n");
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
            /* v1.89.2：收全家线程留串口痕（火狐静默退场排查） */
            serial_puts("[ex] kt="); serial_putint(p->pid);
            serial_puts("\n");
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
                if (curp == p)                       /* v1.89.53 [csp]：收尸
                                                        收掉自己正踩的槽——
                                                        死槽账本直通车 */
                    printf("[csp] reap freed curp's own slot pid=%d\n",
                           (int)cpid);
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
        /* v1.89.2：子进程退场留串口痕（火狐静默退场排查） */
        serial_puts("[ex] c="); serial_putint(p->pid);
        serial_puts(" code="); serial_putint(code); serial_puts("\n");
        vfs_proc_exit(p);        /* v1.19：fd 表还掉 */
        proc_exec_split_dead(p); /* v1.89.7：exec-split 子退场还 arena 名额 */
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
    csp_check("sigb");           /* v1.89.53 [csp]：r4 崩点第一现场 */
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
    csp_check("tmr");            /* v1.89.53 [csp]：时钟投递路径同查 */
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
    /* v1.89.7：路径串先抄进内核栈——vfork split 之后子的 pd[3..26]
     * 已换成 arena 私有映射，父内存里的 path 串（栈/堆）再也读不到，
     * ffstore_lookup 会拿到垃圾。必须在分家【前】抄。 */
    char pathbuf[64];
    {
        const char *sp = (const char *)path;
        int ci = 0;
        for (; ci < 63; ci++) { char c = sp[ci]; if (!c) break; pathbuf[ci] = c; }
        pathbuf[ci] = 0;
    }
    int was_split = (p->vfork_waiter >= 0);
    /* v1.89.3：vfork 子 exec 前先「分家」——子此刻与父共享 cr3
     *（vfork 语义），exec 的清区+装载若在共享页表上做，父的映射
     * 会被一起抹掉。按 fork 流程给子建一套私有页表（物理映射照
     * 抄父，表页私有），换上后再清区装载就只动子自己的空间。
     * v1.89.7：改走 build_exec_cr3——照抄父的恒等映射会把子的
     * 清区+装载全打到父的物理页上（e26i firefox 跳零页根因），
     * 现在父子物理彻底分家。 */
    if (p->vfork_waiter >= 0) {
        u64 ncr3 = build_exec_cr3();
        if (!ncr3) return (long)-12;                 /* -ENOMEM */
        /* v1.89.49：领块即登记——build_exec_cr3 内已 exec_split_alive++，
         * 这里立刻挂 is_exec_split，装载窗口内失败/成功都由退场路径
         * 统一归还；成功末尾不再重复 ++（旧口径装载窗口 alive=0，
         * 另一核并发 exec 误判「全死光」回绕清零，抹掉本 exec 脚下
         * arena 页表——五桶崩溃族根因，01:23 班定谳）。 */
        p->is_exec_split = 1;
        p->cr3 = ncr3;
        p->cr3_user = kpti_build_shadow(ncr3);       /* v1.60 KPTI：新影子 */
        asm volatile("mov %0, %%cr3" :: "r"(ncr3));  /* 立即分家，装载走新表 */
        /* v1.90.0：exec 直达用户态不过调度点，三本账必须就地同步——
         * 段风暴根因（00:23 班定谳）：① kpti_ucr3 还揣着父的影子，
         * sysret 回用户桩把子切回父空间，子把父空间已自举过的 ld.so
         * 再自举一遍 = .dynamic 地址双加基址 = 野写段风暴；② kpti_kcr3
         * 滞留主空间，风暴后内核验尸看错表；③ cur_cr3 滞留旧值，下次
         * 调度切回 cr3==cur_cr3 旧值的任务会漏 mov。 */
        kpti_kcr3 = ncr3;                            /* 进内核锚点同步 */
        kpti_ucr3 = p->cr3_user;                     /* 回用户锚点=子自己的影子 */
        cur_cr3 = ncr3;                              /* 调度器账本同步，防漏 mov */
        serial_puts("[vfp] c cr3="); serial_puthex64(ncr3); serial_puts("\n");
        kpti_walk_dump(p->cr3_user, 0x4021000UL, "vfp"); /* v1.91.5 诊断：子影子就位即查 */
    }
    /* v1.89.5：exec 现场追踪（串口镜像）——e26f 判读定案 spawn 子
     * exit 127 = execve 失败，但失败在哪一步没痕迹。路径在此处
     * （清区前）仍可读，先落串口再查表。 */
    serial_puts("[exec] path=\""); serial_puts(pathbuf); serial_puts("\"\n");
    /* v1.89.87 [curA]：exec 入口 curp 对账拍——pid≠cur 即跨核踩踏/身份漂移 */
    serial_puts("[curA] pid="); serial_putint(p->pid);
    serial_puts(" cur="); serial_putint(curp ? curp->pid : 0); serial_puts("\n");
    /* 路径表：MiniOS 没有目录树，先认这几张熟面孔
       （v1.29：/bin/envdump = 环境变量演示，execve 子进程用） */
    static const char *names[] = { "/bin/hello", "/bin/hello2", "/bin/envdump", 0 };
    static const int lbas[] = { LINUX_PROG2_LBA, LINUX_PROG3_LBA, LINUX_PROGENV_LBA };
    int lba = -1;
    for (int i = 0; names[i]; i++)
        if (str_eq_p(pathbuf, names[i])) { lba = lbas[i]; break; }

    u64 entry = 0;
    if (lba >= 0) {
        /* 静态程序老路。v1.89.5：动态全局先清账——上一个动态程序
         * （如 plugin-container）留下的 AT_BASE/AT_ENTRY 不能漏给
         * 静态程序的 auxv。 */
        linux_interp_base = 0;
        linux_prog_entry = 0;
        g_interp_entry = 0;                  /* v1.89.21 探针：静态程序无自举可采 */
        g_interp_pid = -1;
        /* 真 execve 给的是全新地址空间；这里把整个用户区清零，
         * 抹掉前一个程序的一切残留——尤其是它的 TLS/TCB：
         * 新程序在自己 arch_prctl 之前继承着旧 FS.base，glibc 的
         * malloc 会先读 fs-0x38（tcache 指针），不清零就会拿到
         * 旧程序的堆块链，拿着陈年指针一走就崩。
         * v1.34 修复：先解锁本地址空间的用户页——fork 来的子进程
         * 继承着父程序的只读代码页，不清锁清零第一步就撞墙。 */
        vm_user_reset();
        for (u64 *q = (u64 *)0x200000UL; q < (u64 *)0x600000UL; q++) *q = 0;
        entry = elf_load_disk(lba);
    } else {
        /* v1.89.5：/ffx/ 仓路径放行——火狐 posix_spawn 起的
         * plugin-container 全套走这里。此前路径表只有三张熟面孔，
         * spawn 子进程一律 -ENOENT → glibc 子进程 exit 127 → 火狐
         * 回退路径二次初始化 mojo 撞断言。任何 /ffx/ 仓内 ELF
         * （含 PIE+interp）现在都能 execve。 */
        struct ff_ent *fe = ffstore_lookup(pathbuf);
        if (!fe) { linux_exec_capture_reset(); return (long)-2; }   /* -ENOENT */
        elf_src_disk = 2;
        entry = elf_load_disk_sl(fe->lba, 0);   /* 装载器内部自带清区+清锁 */
        if (!entry) { elf_src_disk = 0; linux_exec_capture_reset(); return (long)-8; }
        /* v1.89.16 分段标记：主程序装载完成。停滞若卡在本行之前，
         * 问题在 elf_load_disk_sl（glxtest 本体）；之后见 interp 探针。 */
        serial_puts("[ex] m="); serial_puthex64(entry); serial_puts("\n");
        if (elf_has_interp) {
            struct ff_ent *le = ffstore_lookup("/ffx/lib64/ld-linux-x86-64.so.2");
            if (!le) { elf_src_disk = 0; linux_exec_capture_reset(); return (long)-8; }
            u64 ientry = elf_load_interp(le->lba, INTERP_BASE);
            elf_src_disk = 0;
            if (!ientry) { linux_exec_capture_reset(); return (long)-8; }
            /* v1.89.15 探针：ld.so 0 号段尾部（RELR 表 0xda8..0xdc0）落盘后
             * 立刻倾倒，验证引导自重定位读到的表项与文件一致。 */
            serial_puts("[i]relr=");
            for (u64 a = INTERP_BASE + 0xda8; a < INTERP_BASE + 0xdc0; a += 8)
                serial_puthex64(*(u64 *)a), serial_puts(" ");
            serial_puts("\n[i]dptr=");
            serial_puthex64(*(u64 *)(INTERP_BASE + 0x37ec8 + 8));
            serial_puts(" f38=");
            serial_puthex64(*(u8 *)(INTERP_BASE + 0x38e06));
            serial_puts("\n");
            linux_interp_base = INTERP_BASE;     /* AT_BASE：ld.so 装在哪 */
            linux_prog_entry = entry;            /* AT_ENTRY：主程序入口 */
            /* v1.89.21 探针：登记 ld.so 入口与 pid，sched.c 轨迹采样用 */
            g_interp_entry = ientry;
            g_interp_pid = p->pid;
            entry = ientry;                      /* 先跳 ld.so 自举 */
        } else {
            elf_src_disk = 0;
        }
        /* exe 路径记账：execve 换映像不走 proc_create_main（那里才
         * 消费 proc_pending_exe），直接落本进程账本供
         * readlink(/proc/self/exe) 用。 */
        {
            int ei = 0;
            const char *ep = pathbuf;
            for (; ep[ei] && ei < 62; ei++) p->exe_path[ei] = ep[ei];
            p->exe_path[ei] = 0;
        }
        serial_puts("[exec] ffload ok entry="); serial_puthex64(entry); serial_puts("\n");
    }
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
    /* v1.89.3：vfork 子 exec 成功——叫醒挂起中的父（posix_spawn
     * 的父进程此刻才被放行，真 Linux 语义）。失败路径不清标记，
     * 子会 _exit 走僵尸收尸路径经 wake_parent_of 放行父。 */
    if (p->vfork_waiter >= 0) {
        /* v1.89.85：先清账再叫醒（丢唤醒竞态修复，04:23 班 [urip]
         * 定谳）——旧序先 wake 后清，双核下父在另一核被叫醒后立刻
         * 复查 vfork_waiter 仍 ≥0（本核还没清），条件不满足再次
         * sched_block 入睡，此后无人再叫：firefox 主进程永久卡死
         * 在 proc_do_clone vfork 循环（r18988 采样 108 次定格 hlt
         * 下一条）。先清 -1 再 wake，父醒来必见账清，竞态窗口关死。 */
        int vw = p->vfork_waiter;
        p->vfork_waiter = -1;
        sched_wake_slot(vw);
        /* v1.89.49：登记已前移到领块处（build_exec_cr3 调用点挂
         * is_exec_split、分配器内 alive++），成功路径不再重复登记。 */
    }
    serial_puts("[ex] r=0\n");
    p->exec_fresh = 1;   /* v1.89.86：待首调度拍（sched.c [fst]） */
    /* v1.89.87 [fstX]：exec 成功返回前补拍——[fst] 挂调度切换点，
     * exec 后任务原地继续执行不经切换，故 [fst] 永不触发（06:23 班
     * 盲区定谳）。此处打 pid 与 curp 对账 + 首拍 rip（entry）。 */
    {
        /* frame[13]：syscall 桩 rcx = sysret 落点 = 新程序入口 rip */
        serial_puts("[fstX] pid="); serial_putint(p->pid);
        serial_puts(" cur="); serial_putint(curp ? curp->pid : 0);
        serial_puts(" entry="); serial_puthex64(frame[13]);
        serial_puts("\n");
    }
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
    /* v1.89.2：信号边界了断（非主进程）留串口痕 */
    serial_puts("[ex] s="); serial_putint(p->pid);
    serial_puts(" sig="); serial_putint(sig); serial_puts("\n");
    proc_exec_split_dead(p);     /* v1.89.7：exec-split 子退场还 arena 名额 */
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
        /* v1.89.2：信号了断（非主进程）留串口痕 */
        serial_puts("[ex] s="); serial_putint(p->pid);
        serial_puts(" sig="); serial_putint(sig); serial_puts("\n");
        /* v1.89.90：退场清算对齐 proc_thread_exit——信号死的线程
         * 也要清算 robust 锁、清 child_tidptr 并叫醒 join 的人。
         * 缺口机制（r18998a 判读）：glxtest 走 pf_recover 守卫
         * proc_sig_exit 退场后，join 它的线程（44）永远等不到
         * tid 清零——futex 永无 wake。 */
        proc_robust_release(p);      /* 清算锁着没放的 futex */
        if (p->child_tidptr) {
            *(u32 *)p->child_tidptr = 0;               /* join 的闹钟 */
            serial_puts("[ctix]p"); serial_putint(p->pid);
            serial_putc_s('t'); serial_puthex64(p->child_tidptr);
            serial_puts("\n");
            futex_wake_addr(p->child_tidptr, 1);       /* 叫醒 join 的人 */
        }
        proc_exec_split_dead(p);     /* v1.89.7：exec-split 子退场还 arena 名额 */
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
        void *dead = p->kstack_base;   /* v1.91.7：先摘指针再进坟场 */
        p->kstack_base = 0;
        kstack_retire(dead);
    }
    if (p && p->is_thread) { p->used = 0; p->state = P_FREE; }
}

/* ---- 每进程的 TLS 同步（linuxabi 的 arch_prctl 用） ---- */
void proc_arch_set_fs(u64 base) { if (curp) curp->fs_base = base; }
