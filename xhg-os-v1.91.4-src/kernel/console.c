/* ============================================================
 * MiniOS v0.8 — 图形控制台：在像素上画字
 * 引导阶段抓了 ROM 8x8 字体放在 0x5000。这里把每个字符当
 * 8x8 像素小图逐位画出来。
 * v1.23 起画在 VBE 高分屏上（gfx.c）：逻辑坐标不变（8x8 一格），
 * gfx 层自动放大 2 倍——字大了一倍，行列数也更多。
 * ============================================================ */
#include "kernel.h"

#define FONT    ((u8 *)0x5000)
#define COLS    (gfx_w / 8)
#define CHAR_H  8

static int cur_row = 0;
static int cur_col = 0;
static char cur_color = 0x0F;   /* 前景色；背景固定黑 */
static int held = 0;            /* 画图期间暂停打印 */

/* ---- v1.8 中文模式：行高 8→13，汉字 12x13 占两个 ASCII 格 ---- */
static int cn_on = 0;
static int cur_lh = 8;          /* 当前行高（逻辑像素） */

void console_cn(int on) {
    cn_on = on;
    cur_lh = on ? 13 : 8;
    cur_row = 0;
    cur_col = 0;
}

int console_cn_on(void) { return cn_on; }

static int console_rows(void) { return gfx_h / cur_lh; }

/* 查汉字字形：font_cn.c 里生成的子集字库，没收到就画空框
   （cn_glyph_t / cn_font / cn_font_find 的声明在 kernel.h，桌面也用） */
#define CN_GH 13                          /* 汉字 12 宽 x 13 高 */
static void draw_hanzi(int row, int col, u32 cp, char fg, char bg) {
    int idx = cn_font_find(cp);
    int px = col * CHAR_H;
    int py = row * cur_lh;
    for (int r = 0; r < CN_GH; r++) {
        u16 bits = idx >= 0 ? ((u16)cn_font[idx].bits[r*2] << 8) | cn_font[idx].bits[r*2+1] : 0;
        for (int c = 0; c < 12; c++) {
            int on = idx >= 0 && ((bits >> (11 - c)) & 1);
            /* 没字就画个空心框占位，一眼看出字库缺字 */
            int box = idx < 0 && (r == 0 || r == CN_GH - 1 || c == 0 || c == 11);
            gfx_putpixel(px + c, py + r, (on || box) ? fg : bg);
        }
    }
}

/* UTF-8 收包机：三字节一个汉字，收齐就上屏 */
static int u8_state = 0;
static u32 u8_cp = 0;

void console_set_color(char color) { cur_color = color; }

void console_hold(int on) { held = on; }

int console_midrow(void) { return cur_col > 0; }

void console_clear(void) {
    gfx_clear();
    cur_row = 0;
    cur_col = 0;
}

/* 把一个字符画在 (row, col) 格子里：fg 前景，bg 背景色 */
static void draw_char(int row, int col, char c, char fg, char bg) {
    u8 *glyph = FONT + (u8)c * CHAR_H;
    int px = col * CHAR_H;
    int py = row * cur_lh;
    for (int r = 0; r < CHAR_H; r++) {
        u8 bits = glyph[r];
        for (int b = 0; b < CHAR_H; b++)
            gfx_putpixel(px + b, py + r, (bits >> (7 - b)) & 1 ? fg : bg);
    }
}

/* 擦掉一个格子（退格用） */
static void erase_char(int row, int col) {
    draw_char(row, col, ' ', 0, 0);
}

/* 屏幕满了就整体上滚一行，最底行清空 */
static void scroll_up(void) {
    gfx_scroll(cur_lh);
    cur_row = console_rows() - 1;
}

/* ---- v1.1 管道捕获：设了缓冲区后，打印全部改写进缓冲区，不画屏 ----
 * 管道左边的命令就这么被「接住」，右边命令再从缓冲区里读。 */
static char *cap_buf = 0;
static int   cap_len = 0, cap_max = 0;

void console_capture(char *buf, int cap) {
    if (!buf) {                          /* 停止捕获：只摘缓冲，长度留着数 */
        cap_buf = 0;
        cap_max = 0;
        return;                          /* v1.65 修复：以前把 cap_len 一并清零，
                                            停止后再读长度永远是 0——重定向
                                            写出去全是 0 字节空文件 */
    }
    cap_buf = buf;
    cap_max = cap;
    cap_len = 0;
    buf[0] = 0;
}

int console_captured_len(void) { return cap_len; }

/* ---- v1.63：跨核打印闸 ----
   两个核同时 printf 会把画面搅得一行东一行西。自旋锁护住
   整个画字过程；同核中断在打印半路又进来打（比如缺页报告），
   靠 owner+depth 放行，不然自己跟自己死锁。 */
static volatile int print_lock = 0;
static int print_owner = -1;
static int print_depth[2];

static void console_putc_raw(char c) {
    if (cap_buf) {                       /* 管道模式：只记账，不上屏 */
        if (cap_len < cap_max - 1) {
            cap_buf[cap_len++] = c;
            cap_buf[cap_len] = 0;
        }
        return;
    }
    if (held) return;                    /* 画图呢，别往画面上糊字 */
    /* 中文模式接住 UTF-8：三字节收齐一个码点，查字库画 12x13 */
    u8 b = (u8)c;
    if (cn_on && (b & 0x80)) {
        if (u8_state == 0 && (b & 0xE0) == 0xE0) {
            u8_cp = b & 0x0F;
            u8_state = 2;
        } else if (u8_state) {
            u8_cp = (u8_cp << 6) | (b & 0x3F);
            if (--u8_state == 0) {
                draw_hanzi(cur_row, cur_col, u8_cp, cur_color, 0);
                cur_col += 2;
                if (cur_col >= COLS) { cur_col = 0; cur_row++; }
            }
        }
        if (cur_row >= console_rows())
            scroll_up();
        return;
    }
    if (c == '\n') {
        cur_col = 0;
        cur_row++;
    } else if (c == '\b') {
        if (cur_col > 0) {
            cur_col--;
            erase_char(cur_row, cur_col);
        }
    } else {
        draw_char(cur_row, cur_col, c, cur_color, 0);
        cur_col++;
        if (cur_col >= COLS) { cur_col = 0; cur_row++; }
    }
    if (cur_row >= console_rows())
        scroll_up();
}

void console_putc(char c) {
    int core = smp_cur_core();
    if (print_owner != core) {           /* 别家核拿着锁：自旋等它画完 */
        while (__sync_lock_test_and_set(&print_lock, 1)) { }
        print_owner = core;
    }
    print_depth[core]++;
    console_putc_raw(c);
    if (--print_depth[core] == 0) {      /* 最外层才还锁 */
        print_owner = -1;
        __sync_lock_release(&print_lock);
    }
}

void console_puts(const char *s) {
    while (*s) console_putc(*s++);
}

/* 十进制打印（支持负数） */
static void print_dec(long v) {
    char buf[24];
    int i = 0;
    unsigned long u;
    if (v < 0) { console_putc('-'); u = (unsigned long)(-(v + 1)) + 1; }
    else u = (unsigned long)v;
    if (u == 0) { console_putc('0'); return; }
    while (u) { buf[i++] = '0' + (char)(u % 10); u /= 10; }
    while (i) console_putc(buf[--i]);
}

/* 64 位十六进制（带 0x 前缀，固定 16 位）
   v1.89.30：算术出位，删 hex[] 表——表前 8 字节正是污染特征常量
   0x3736353433323130（"01234567"），movabs 装寄存器即嫌疑污染源，
   决定性实验：全内核摘除该常量后看 [sk] 命中与重启消失否。 */
static void print_hex(u64 v) {
    console_puts("0x");
    for (int i = 60; i >= 0; i -= 4) {
        u64 d = (v >> i) & 0xF;
        console_putc((char)(d < 10 ? '0' + d : 'A' + d - 10));
    }
}

/* 32 位十六进制：无前缀、无前导零，0 就打一个 0（v1.89.30 算术出位） */
static void print_hex32(u32 v) {
    int started = 0;
    for (int i = 28; i >= 0; i -= 4) {
        u32 d = (v >> i) & 0xF;
        if (d || started || i == 0) {
            console_putc((char)(d < 10 ? '0' + d : 'A' + d - 10));
            started = 1;
        }
    }
}

/* 迷你 printf：%s %c %d %x %% + v1.89.1 的 %lx/%ld/%llx/%lld/%lu
   （linuxabi.c clone 跟踪用 64 位格式，以前 default 分支打 '?'） */
void printf(const char *fmt, ...) {
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') { console_putc(*p); continue; }
        p++;
        if (*p == 'l') {                       /* l / ll 修饰符：按 64 位取参 */
            p++;
            if (*p == 'l') p++;
            if (*p == 'x') print_hex(__builtin_va_arg(ap, u64));
            else if (*p == 'd') print_dec(__builtin_va_arg(ap, long));
            else if (*p == 'u') print_dec((long)__builtin_va_arg(ap, unsigned long));
            else { console_putc('?'); if (!*p) break; }
        }
        else switch (*p) {
        case 's': console_puts(__builtin_va_arg(ap, const char *)); break;
        case 'c': console_putc((char)__builtin_va_arg(ap, int)); break;
        case 'd': print_dec(__builtin_va_arg(ap, long)); break;
        case 'x': print_hex32(__builtin_va_arg(ap, u32)); break;
        case '%': console_putc('%'); break;
        default:  console_putc('?'); break;
        }
        if (!*p) break;
    }
    __builtin_va_end(ap);
}

/* ---- v1.85 调试：COM1 串口镜像 ----
   屏显会被滚掉，GUI 长输出里早先的 [uid] 行抓不到。
   QEMU 挂 -serial file: 后这里写的每个字节都全量落盘。 */
#define COM1_PORT 0x3F8
static int serial_ready = 0;
/* v1.89.25 [hb] 停滞族心跳采样：串口每发一个字符 +1，
 * 调度器时钟中断据此判断「串口静默多久了」。 */
volatile u32 g_serial_beat = 0;
static void serial_init_once(void) {
    outb(COM1_PORT + 1, 0x00);   /* 关串口中断 */
    outb(COM1_PORT + 3, 0x80);   /* DLAB=1 */
    outb(COM1_PORT + 0, 0x01);   /* 除数 1 = 115200 */
    outb(COM1_PORT + 1, 0x00);
    outb(COM1_PORT + 3, 0x03);   /* 8N1 */
    outb(COM1_PORT + 2, 0xC7);   /* FIFO 清空使能 */
    outb(COM1_PORT + 4, 0x0B);   /* RTS/DSR/OUT2 */
    serial_ready = 1;
}
/* v1.89.69 [fld] 洪流断路器：r18968a 六轮全灭于「dp=」垃圾直写串口
 * 洪流（风暴族新变体，t≈275-281s，r5 变体=垃圾执行坠 kmain flagbuf
 * 区三重故障），洪流轮无任何异常现场可抓（外部击杀收轮）。本哨兵在
 * 串口唯一出口 serial_putc_s 内做速率审计：单 tick（10ms）发出字节
 * 超 FLD_TICK_LIMIT 即判定洪流——正常输出（zp 逐 MB 一行、hb 2s 一行）
 * 单 tick 至多几十字节，余量百倍。命中即打 [fld] 现场（调用方 RIP、
 * 任务号、tick），随后 xgate_blow 蓄意三重故障：reset_ctx 定案帧=
 * 洪流现行 RIP，同时终结洪流提前收轮，int 日志不再膨胀。若洪流绕过
 * 本出口（垃圾执行自备 out 指令直打端口），本哨兵不触发不误伤——
 * 该情形交由端口位图陷阱另案。 */
/* v1.90.01：2048→16384——r19007a 实测 ld.so 自举 [wpd] 9 发+[wpdD]
 * 全表+auxv dump 挤在同一 tick≈2.3K 字符，探针自淹触发 [fld] 提前
 * 收轮（风暴点未到）。真风暴（[pf] 逐故障打印）每 tick 远超此量，
 * 哨兵仍在位。 */
#define FLD_TICK_LIMIT 16384
void serial_putc_s(char c) {
    static u32 fld_tick = 0, fld_cnt = 0;
    if (!serial_ready) serial_init_once();
    g_serial_beat++;                        /* v1.89.25 [hb] 活动计数 */
    /* v1.89.69 [fld] 速率审计（在写出前判定，防现场被洪流淹没） */
    if (sys_ticks != fld_tick) { fld_tick = sys_ticks; fld_cnt = 0; }
    static u8 fld_tripped;
    if (++fld_cnt > FLD_TICK_LIMIT && !fld_tripped) {
        fld_tripped = 1;                   /* 一次性闸门：[fld] 打印自身字符不再重入 */
        void *ra = __builtin_return_address(0);
        serial_puts("[fld] rip=0x"); serial_puthex64((unsigned long)ra);
        serial_puts(" task="); serial_putint(sched_cur_task());
        serial_puts(" t="); serial_putint((int)sys_ticks);
        serial_puts("\n");
        xgate_blow((u64)ra, 0);            /* noreturn：定案帧进 reset_ctx */
    }
    while (!(inb(COM1_PORT + 5) & 0x20)) { }   /* 等发送保持寄存器空 */
    outb(COM1_PORT, (u8)c);
}
void serial_puts(const char *s) {
    while (*s) serial_putc_s(*s++);
}
void serial_putint(int v) {
    char buf[12];
    int i = 0;
    unsigned u = (unsigned)v;
    if (v < 0) { serial_putc_s('-'); u = (unsigned)(-(long)v); }
    if (u == 0) { serial_putc_s('0'); return; }
    while (u) { buf[i++] = '0' + (char)(u % 10); u /= 10; }
    while (i) serial_putc_s(buf[--i]);
}
/* v1.89.2 调试：64 位十六进制串口输出（clone/exit/mmap 跟踪用，
 * printf 不进串口镜像，关键路径跟踪必须直接走 serial_*）
 * v1.89.30：算术出位（小写 16 位无前缀，格式不变）——原 hx[] 表
 * 前 8 字节同是污染特征常量，改 serial_puthex64 不摘表则实验无效。 */
void serial_puthex64(unsigned long v) {
    for (int i = 60; i >= 0; i -= 4) {
        unsigned long d = (v >> i) & 0xF;
        serial_putc_s((char)(d < 10 ? '0' + d : 'a' + d - 10));
    }
}
