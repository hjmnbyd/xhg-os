/* ============================================================
 * MiniOS v1.1 — 系统调用处理（int 0x80）
 * 用户程序在 ring 3，摸不到内核函数，想要服务就 int 0x80：
 *   rax = 调用号，rdi/rsi/rdx = 参数，返回值放 rax。
 * exit 特殊：它把中断帧改写成「回 ring 0」——落点 user_resume，
 * 栈换回 shell 的，等于用户程序把控制权还给了 shell。
 * ============================================================ */
#include "kernel.h"

/* 系统调用号（app3.c 里有一份对应的） */
#define SYS_PRINT   1
#define SYS_EXIT    2
#define SYS_SLEEP   3
#define SYS_TICKS   4
#define SYS_FSWRITE 5
#define SYS_FSREAD  6

extern u64 saved_rsp;      /* user.asm：进 ring 3 前的 ring 0 栈指针 */

int user_exit_code;        /* exit 的退出码，user_resume 打印用 */

/* 中断帧：int80_stub 的 15 个寄存器之后就是这五个 */
struct iret_frame {
    u64 rip, cs, rflags, rsp, ss;
};

u64 int80_handler(u64 nr, u64 a1, u64 a2, u64 a3, u64 *iret) {
    struct iret_frame *f = (struct iret_frame *)iret;
    /* v1.89.88 [i80]：int80 全量身份拍——[sc] 只盖 syscall 路，int80 是
     * 观测盲区；r18993a 定谳 45 零 [sc]，若 45 走 int80 此处现形。 */
    serial_puts("[i80] pid=");
    serial_putint(proc_cur_pid());
    serial_puts(" nr=");
    serial_putint((int)nr);
    serial_puts("\n");
    switch (nr) {
    case SYS_PRINT:
        sched_hold(1);
        printf("%s", (const char *)a1);
        sched_hold(0);
        return 0;
    case SYS_EXIT:
        /* 改写中断帧：iretq 直接回 ring 0 的 user_resume，
           栈也换回 shell 的——用户程序到此为止 */
        /* v1.89.88 [x80e]：第三处无守卫换壳点抓现行——此处把任意进程的
         * iret 帧改写成 cs=0x18(ring0)+rsp=saved_rsp(shell 栈)，与 user.asm
         * 两条退出路径同罪但 C 侧无 is_main 检查；[xs] 已排除 asm 路，
         * 此拍验 45 是否经 int80 exit 被换壳。 */
        serial_puts("[x80e] pid=");
        serial_putint(proc_cur_pid());
        serial_puts("\n");
        user_exit_code = (int)a1;
        f->rip    = (u64)user_resume;
        f->cs     = 0x18;
        f->rflags = 0x202;
        f->rsp    = saved_rsp;
        f->ss     = 0x10;
        return 0;
    case SYS_SLEEP: {
        u32 start = sys_ticks;
        /* 坑：int 0x80 是中断门，进来 IF 就被 CPU 关了——
           直接 hlt 等不来自时钟中断，永远睡不醒（实测死锁）。
           sti; hlt 是经典写法：开中断睡，下个 tick 醒来接着判 */
        while (sys_ticks - start < (u32)a1)
            asm volatile("sti; hlt");    /* 睡够 n 个 tick，让出 CPU */
        return 0;
    }
    case SYS_TICKS:
        return sys_ticks;
    case SYS_FSWRITE:
        return (u64)fs_write((const char *)a1, (const char *)a2);
    case SYS_FSREAD:
        return (u64)fs_read((const char *)a1);
    default:
        return (u64)-1;                  /* 没这个调用 */
    }
}
