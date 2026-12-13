/* ============================================================
 * MiniOS v1.33 — POST 开机自检（Power-On Self-Test）
 * 真机 BIOS 开机那套「嘀一声再进系统」的仪式感：CPU、内存、
 * 硬盘、键盘控制器、中断控制器、计时器、时钟、串口、显示，
 * 一项项点名，全过才放行进内核横幅；内存坏了直接停机。
 * shell 里敲 post 可以随时重跑一遍（浅检，不动用户区）。
 * ============================================================ */
#include "kernel.h"
#include "xhg.h"     /* v1.34：XHG Turbo X 哈希（KAT + 内核指纹） */

static int post_pass, post_fail;   /* 本轮通过/失败计数 */

static inline u64 rdtsc(void) {
    u32 lo, hi;
    asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((u64)hi << 32) | lo;
}

static void cpuid(u32 leaf, u32 *a, u32 *b, u32 *c, u32 *d) {
    asm volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf));
}

/* 简易 strlen（-fno-builtin 下自己数） */
static int slen(const char *s) {
    int n = 0;
    while (s[n]) n++;
    return n;
}

/* sprintf_：只拼 %s %d 的小工具（POST 里别为几行字搬大 printf） */
static void sprintf_(char *out, const char *fmt, ...) {
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    char *o = out;
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') { *o++ = *p; continue; }
        p++;
        if (*p == 's') {
            const char *s = __builtin_va_arg(ap, const char *);
            while (*s) *o++ = *s++;
        } else if (*p == 'd') {
            long v = __builtin_va_arg(ap, long);
            char tmp[12];
            int i = 0, neg = v < 0;
            u32 uv = neg ? -(u32)v : (u32)v;
            do { tmp[i++] = '0' + uv % 10; uv /= 10; } while (uv);
            if (neg) *o++ = '-';
            while (i) *o++ = tmp[--i];
        }
    }
    *o = 0;
    __builtin_va_end(ap);
}

/* ---- 报告行：[ OK ] 名字 ......... 详情 ---- */
static void post_line(const char *name, int ok, const char *detail) {
    if (ok) post_pass++; else post_fail++;
    console_set_color(ok ? 0x0A : 0x0C);          /* 绿=过 红=挂 */
    printf("%s[%s] ", ok ? " " : "!", ok ? "OK  " : "FAIL");
    console_set_color(0x0F);
    printf("%s", name);
    for (int n = 11 - slen(name); n > 0; n--) console_putc('.');
    printf(" %s\n", detail);
}

/* ---- PC 喇叭：失败时嘀一声（880Hz，短鸣） ---- */
static void post_beep(void) {
    u32 div = 1193182 / 880;
    outb(0x43, 0xB6);                 /* 通道 2，模式 3 */
    outb(0x42, div & 0xFF);
    outb(0x42, (div >> 8) & 0xFF);
    u8 st = inb(0x61);
    outb(0x61, st | 3);               /* 开喇叭门 + 让通道 2 发声 */
    for (volatile int i = 0; i < 1000000; i++)
        ;
    outb(0x61, st & ~3);              /* 闭嘴 */
}

/* ---- ① CPU：厂商串 + 长模式 + 特征位 ---- */
static int post_cpu(char *out) {
    u32 a, b, c, d;
    char vend[13];
    cpuid(0, &a, &b, &c, &d);
    vend[0] = b & 0xFF; vend[1] = (b >> 8) & 0xFF; vend[2] = (b >> 16) & 0xFF;
    vend[3] = (b >> 24) & 0xFF; vend[4] = d & 0xFF; vend[5] = (d >> 8) & 0xFF;
    vend[6] = (d >> 16) & 0xFF; vend[7] = (d >> 24) & 0xFF;
    vend[8] = c & 0xFF; vend[9] = (c >> 8) & 0xFF; vend[10] = (c >> 16) & 0xFF;
    vend[11] = (c >> 24) & 0xFF; vend[12] = 0;
    cpuid(0x80000001, &a, &b, &c, &d);
    int lm = (d >> 29) & 1;           /* 长模式位 */
    cpuid(1, &a, &b, &c, &d);
    int tsc = (d >> 4) & 1, sse = (d >> 25) & 1, sse3 = (c >> 0) & 1;
    int fam = ((a >> 8) & 0xF) + ((a >> 20) & 0xFF);
    int model = ((a >> 4) & 0xF) | ((a >> 12) & 0xF0);
    if (!lm) { sprintf_(out, "no long mode"); return 0; }
    sprintf_(out, "%s f%d m%d%s%s%s", vend, fam, model,
             tsc ? " TSC" : "", sse ? " SSE2" : "", sse3 ? " SSE3" : "");
    return 1;
}

/* ---- ② 内存：图案测试（写 0xA5/0x5A 读回，再还原原值） ---- */
static int post_mem(int deep, char *out) {
    u32 *base;
    u32 words;
    static u32 shallow_buf[4096];     /* 浅检 16KB 静态缓冲（内核 .bss） */
    if (deep) {
        base = (u32 *)0x300000UL;     /* 用户区开头，开机时还是空地 */
        words = 16384;                /* 64KB */
    } else {
        base = shallow_buf;
        words = 4096;                 /* 16KB */
    }
    for (u32 i = 0; i < words; i++) {
        u32 old = base[i];
        base[i] = 0xA5A5A5A5u;
        if (base[i] != 0xA5A5A5A5u) { base[i] = old;
            sprintf_(out, "mismatch @byte %d", (long)(i * 4)); return 0; }
        base[i] = 0x5A5A5A5Au;
        if (base[i] != 0x5A5A5A5Au) { base[i] = old;
            sprintf_(out, "mismatch @byte %d", (long)(i * 4)); return 0; }
        base[i] = old;                /* 还原，不碰别人的一亩三分地 */
    }
    sprintf_(out, "%d KB ok", deep ? 64 : 16);
    return 1;
}

/* ---- ③ 硬盘：第二块盘 LBA 2048 读一扇区，验 MFS 超级块魔数（v1.71：MFS 搬家） ---- */
static int post_disk(char *out) {
    static u8 sec[512];
    if (ata2_read_sectors(2048, 1, sec) != 0) {
        sprintf_(out, "read error LBA 2048(disk2)");
        return 0;
    }
    u32 magic = sec[0] | (sec[1] << 8) | (sec[2] << 16) | ((u32)sec[3] << 24);
    if (magic == 0x3153464Du) { sprintf_(out, "MFS superblock ok"); return 1; }
    sprintf_(out, "no MFS magic (raw disk)");
    return 1;                        /* 没格式化不算硬件坏，提示即可 */
}

/* ---- ④ 键盘控制器：8042 自检（0xAA → 0x55） ---- */
static int post_kbd(void) {
    inb(0x60);                                    /* 清输出缓冲 */
    for (int i = 0; i < 100000 && (inb(0x64) & 2); i++)
        ;                                         /* 等输入缓冲空 */
    outb(0x64, 0xAA);                             /* 自检命令 */
    for (int i = 0; i < 100000 && !(inb(0x64) & 1); i++)
        ;                                         /* 等结果 */
    return inb(0x60) == 0x55;
}

/* ---- ⑤ 中断控制器：PIC 屏蔽寄存器读回应为重映射后的值 ---- */
static int post_pic(void) {
    return inb(0x21) == 0xFC && inb(0xA1) == 0xEF;
}

/* ---- ⑥ 计时器：PIT 通道 0 锁存两次，计数得在走 ---- */
static u32 pit_count(void) {
    outb(0x43, 0x00);                 /* 锁存通道 0 */
    return inb(0x40) | (inb(0x40) << 8);
}
static int post_pit(void) {
    u32 last = pit_count();
    for (int tries = 0; tries < 50; tries++) {
        for (volatile int i = 0; i < 2000; i++)
            ;
        u32 c = pit_count();
        u32 delta = (last + 11932 - c) % 11932;   /* 模 1 圈的差值 */
        if (delta > 0) return 1;
        last = c;
    }
    return 0;
}

/* ---- ⑦ 实时时钟：CMOS 秒寄存器得是个像样的时间 ---- */
static u8 cmos_read(u8 r) { outb(0x70, r); return inb(0x71); }
static int post_rtc(void) {
    cmos_read(0x0A);                  /* 状态 A：UIP 位 */
    u8 sec = cmos_read(0x00);
    int bcd_ok = ((sec >> 4) <= 5) && ((sec & 0x0F) <= 9);
    int bin_ok = sec <= 59;
    return bcd_ok || bin_ok;
}

/* ---- ⑧ 串口：COM1 自环（MCR loopback，发 0xAE 收 0xAE） ---- */
#define COM1 0x3F8
static int post_serial(void) {
    inb(COM1 + 5); inb(COM1);         /* 清线路状态和接收 */
    u8 mcr = inb(COM1 + 4);
    outb(COM1 + 4, mcr | 0x10);       /* 进自环模式 */
    outb(COM1, 0xAE);
    int ok = 0;
    for (int i = 0; i < 100000; i++)
        if (inb(COM1 + 5) & 1) { ok = inb(COM1) == 0xAE; break; }
    outb(COM1 + 4, mcr);              /* 退出自环 */
    return ok;
}

/* ---- ⑨ 显示：帧缓冲写一个像素读回来（gfx.c 里的自检口） ---- */
extern int gfx_fb_test(void);
static int post_display(void) {
    if (!gfx_ok) return 0;
    return gfx_fb_test();
}

/* ---- ⑩ XHG：自研 Turbo X 哈希已知答案（空串 + "abc"） ----
 * 指纹封印靠它算，哈希实现坏了封印就是摆设——先拿已知答案
 * 考一考（与 Python 版逐位对齐的官方 KAT）。 */
static int post_xhg(char *out) {
    static const u8 KAT_EMPTY[32] = {
        0x95,0x75,0x1c,0x9e,0xf5,0x11,0x14,0x61,0xc5,0xdf,0x5a,0x29,
        0xf7,0xdc,0xf5,0xb6,0xfa,0x07,0x3e,0xbc,0x0d,0x28,0xa4,0x93,
        0xa2,0x6d,0xae,0xb2,0x67,0xf4,0x3e,0x27};
    static const u8 KAT_ABC[32] = {
        0x5a,0x13,0xe5,0x50,0xcc,0xec,0x23,0xf5,0x71,0xfa,0xf5,0x2e,
        0x98,0x7c,0x1f,0x7e,0xad,0x78,0x12,0x7a,0x92,0x9f,0x6f,0x1b,
        0xcd,0x5a,0x3e,0xa4,0x2f,0xc5,0x84,0x12};
    u8 d[32];
    xhgtx_buf("", 0, d);
    for (int i = 0; i < 32; i++)
        if (d[i] != KAT_EMPTY[i]) { sprintf_(out, "KAT empty mismatch"); return 0; }
    xhgtx_buf("abc", 3, d);
    for (int i = 0; i < 32; i++)
        if (d[i] != KAT_ABC[i]) { sprintf_(out, "KAT abc mismatch"); return 0; }
    sprintf_(out, "turbo x KAT ok");
    return 1;
}

/* ---- ⑪ 封印：内核只读区 XHG 指纹对暗号（防开机篡改） ----
 * 构建时把指纹封在 LBA 260；这里现场重算比对。盘上内核被
 * 动过一个字节就对不上——红灯 + 嘀一声，篡改藏不住。 */
static int post_seal(char *out) {
    u32 ro_end;
    u8 expect[32], actual[32];
    if (xhg_seal_read(&ro_end, expect) != 0) {
        sprintf_(out, "no seal on disk");
        return 0;
    }
    xhg_kernel_digest(ro_end, actual);
    for (int i = 0; i < 32; i++)
        if (actual[i] != expect[i]) {
            sprintf_(out, "TAMPER! byte mismatch");
            return 0;
        }
    sprintf_(out, "kernel %d KB verified", (int)(ro_end / 1024));
    return 1;
}

/* ---- TSC 计时：拿 PIT 校准出 10ms 对应多少周期 ---- */
static u64 tsc_10ms(void) {
    u32 last = pit_count();
    u64 t0 = rdtsc();
    for (;;) {
        u32 c = pit_count();
        u32 delta = (last + 11932 - c) % 11932;
        if (delta >= 1193) return rdtsc() - t0;   /* 差满 10% 圈 ≈ 10ms */
        last = c;
    }
}

/* ---- 主流程：deep=1 开机深检（含 64KB 内存图案），0=shell 浅检 ----
 * 返回失败项数；开机深检时内存挂了直接停机（内存坏 = 啥都别谈）。 */
int post_run(int deep) {
    char detail[80];
    post_pass = post_fail = 0;

    console_set_color(0x0E);
    printf("\nXHG OS POST v1.67\n");
    console_set_color(0x0F);

    u64 t0 = rdtsc();
    u64 cal = tsc_10ms();             /* 先量好尺子再开跑 */

    post_line("CPU", post_cpu(detail), detail);

    int mem_ok = post_mem(deep, detail);
    post_line("Memory", mem_ok, detail);

    post_line("Disk 0", post_disk(detail), detail);

    int kbd_ok = post_kbd();
    post_line("Keyboard", kbd_ok, kbd_ok ? "8042 self-test ok" : "8042 no 0x55");

    post_line("PIC", post_pic(), "vectors 0x20/0x28 ok");
    post_line("PIT", post_pit(), "channel 0 counting");
    post_line("RTC", post_rtc(), "clock sane");
    post_line("Serial", post_serial(), "COM1 loopback ok");
    post_line("Display", post_display(), gfx_ok ? "framebuffer ok" : "no VBE fb");
    post_line("XHG", post_xhg(detail), detail);          /* v1.34：自研哈希 KAT */
    post_line("Seal", post_seal(detail), detail);        /* v1.34：内核指纹防篡改 */

    u64 cyc = rdtsc() - t0;
    u32 ms = (u32)(cyc * 10 / (cal ? cal : 1));
    console_set_color(post_fail ? 0x0C : 0x0A);
    printf("POST: %d passed, %d failed, %d ms\n", post_pass, post_fail, ms);
    console_set_color(0x0F);
    if (post_fail) post_beep();

    if (deep && !mem_ok) {            /* 内存坏 = 没法往下走 */
        console_set_color(0x0C);
        printf("FATAL: memory self-test failed, halting.\n");
        console_set_color(0x0F);
        for (;;) asm volatile("cli; hlt");
    }
    return post_fail;
}
