/* ============================================================
 * MiniOS v1.31 — termios 终端模式（六步兼容层第五步）
 * 让 glibc 程序用 tcgetattr/tcsetattr 控制终端行为：
 *   ECHO 关  → 按键不回显（密码场景）
 *   ICANON 关 → 逐字符直读（不等回车）
 *   ISIG     → Ctrl+C 产生 SIGINT（走 v1.30 信号机制）
 * 布局按 x86-64 glibc struct termios（60 字节）：
 *   c_iflag(0) c_oflag(4) c_cflag(8) c_lflag(12) c_line(16)
 *   c_cc[32](17..48) pad c_ispeed(52) c_ospeed(56)
 * 支持范围（其余位收下但不解释）：
 *   lflag：ECHO/ICANON/ISIG；c_cc：VMIN/VTIME
 *   VMIN=0/VTIME>0 的超时读未实现，按 VMIN=1 处理（文档口径）
 * 状态全局一份（模拟前台 tty）：linux_exec 起点重置为默认，
 * 程序忘恢复也不污染下一个程序；shell 自带回显不受影响。
 * ============================================================ */
#include "kernel.h"

#define TERMIOS_SZ 60
#define TC_GETS 0x5401
#define TC_SETS 0x5402
/* c_lflag 位（与 Linux 一致） */
#define T_LFLAG   12             /* tbuf 里 lflag 的字节偏移 */
#define T_CCC     17             /* c_cc[0] 的字节偏移 */
#define L_ISIG    0x1
#define L_ICANON  0x2
#define L_ECHO    0x8
#define VTIME_I   5
#define VMIN_I    6

static u8 tbuf[TERMIOS_SZ];
static int t_init = 0;

static void term_default(void) {
    *(u32 *)(tbuf + 0)  = 0;                       /* c_iflag */
    *(u32 *)(tbuf + 4)  = 0;                       /* c_oflag */
    *(u32 *)(tbuf + 8)  = 0;                       /* c_cflag */
    *(u32 *)(tbuf + T_LFLAG) = L_ISIG | L_ICANON | L_ECHO;
    tbuf[16] = 0;                                  /* c_line */
    for (int i = 0; i < 32; i++) tbuf[T_CCC + i] = 0;
    tbuf[T_CCC + VMIN_I] = 1;                      /* VMIN=1 */
    tbuf[T_CCC + VTIME_I] = 0;                     /* VTIME=0 */
    *(u32 *)(tbuf + 52) = 38400;                   /* c_ispeed（摆设） */
    *(u32 *)(tbuf + 56) = 38400;                   /* c_ospeed（摆设） */
    t_init = 1;
}

/* linux_exec 起点：每个 glibc 程序从默认 cooked 模式开始 */
void termios_reset(void) { term_default(); }

/* ioctl(0, TCGETS/TCSETS, arg)：返回 0 / -25(-ENOTTY)
 * 线格式是 40 字节「内核 termios」（glibc 的 struct __kernel_termios）：
 *   iflag(0) oflag(4) cflag(8) lflag(12) c_line(16) c_cc[19](17..35) pad(36..39)
 * glibc 静态版 __tcgetattr/__tcsetattr 在自己栈上只开 40 字节缓冲
 * （后面紧跟金丝雀），这里若按 60 字节 POSIX 布局直拷会越界 20 字节，
 * 砸掉金丝雀 → "*** stack smashing detected ***"（v1.31 首测踩坑）。
 * 所以在 ioctl 边界做 40↔60 翻译：c_cc 前 19 项两布局同序
 * （VINTR=0..VMIN=6），POSIX 独有的 c_cc[19..31]/ispeed/ospeed 不出线。 */
#define K_TERMIOS_SZ 40
#define K_CCC 17
#define K_CCC_N 19

int termios_ioctl(u64 cmd, u64 arg) {
    if (!t_init) term_default();
    u8 *u = (u8 *)arg;
    if (cmd == TC_GETS) {
        u8 k[K_TERMIOS_SZ];
        *(u32 *)(k + 0)  = *(u32 *)(tbuf + 0);          /* c_iflag */
        *(u32 *)(k + 4)  = *(u32 *)(tbuf + 4);          /* c_oflag */
        *(u32 *)(k + 8)  = *(u32 *)(tbuf + 8);          /* c_cflag */
        *(u32 *)(k + 12) = *(u32 *)(tbuf + T_LFLAG);    /* c_lflag */
        k[16] = tbuf[16];                               /* c_line */
        for (int i = 0; i < K_CCC_N; i++) k[K_CCC + i] = tbuf[T_CCC + i];
        k[36] = k[37] = k[38] = k[39] = 0;              /* 对齐填充 */
        for (int i = 0; i < K_TERMIOS_SZ; i++) u[i] = k[i];
        return 0;
    }
    if (cmd == TC_SETS) {
        u8 k[K_TERMIOS_SZ];
        for (int i = 0; i < K_TERMIOS_SZ; i++) k[i] = u[i];
        *(u32 *)(tbuf + 0)  = *(u32 *)(k + 0);
        *(u32 *)(tbuf + 4)  = *(u32 *)(k + 4);
        *(u32 *)(tbuf + 8)  = *(u32 *)(k + 8);
        *(u32 *)(tbuf + T_LFLAG) = *(u32 *)(k + 12);
        tbuf[16] = k[16];
        for (int i = 0; i < K_CCC_N; i++) tbuf[T_CCC + i] = k[K_CCC + i];
        return 0;
    }
    return -25;
}

int termios_echo(void)  { return t_init ? (*(u32 *)(tbuf + T_LFLAG) & L_ECHO)   != 0 : 1; }
int termios_canon(void) { return t_init ? (*(u32 *)(tbuf + T_LFLAG) & L_ICANON) != 0 : 1; }
int termios_isig(void)  { return t_init ? (*(u32 *)(tbuf + T_LFLAG) & L_ISIG)   != 0 : 1; }
int termios_vmin(void)  { int v = t_init ? tbuf[T_CCC + VMIN_I] : 1; return v ? v : 1; }
int termios_vtime(void) { return t_init ? tbuf[T_CCC + VTIME_I] : 0; }
