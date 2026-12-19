/* ============================================================
 * MiniOS — 桌面
 * v1.23 起画在 VBE 高分屏上：逻辑坐标 960x540，gfx 层放大 2 倍。
 * v1.59 大改：真·多窗口管理（最多 4 个窗、点标题条拖动、点窗口
 * 置顶、右上角 x 关闭）+ 左下角「开始」菜单（任务管理器 / 关于 /
 * 壁纸 / 终端）+ 底条窗口按钮切换 + 任务管理器窗口（看任务、
 * 一键收任务）+ MFS 壁纸加载（/wp1.raw ~ /wp10.raw，960x540
 * 8 位色，5x5x5 色立方量化，gfx_init 100~224 号色一一对应）。
 * ============================================================ */
#include "kernel.h"
#include "tz.h"     /* v1.89.77：时区模块（默认北京，全球精选表） */

#define FB_W    (gfx_w)
#define FB_H    (gfx_h)
#define FONT    ((u8 *)0x5000)

/* 逻辑色号（gfx_init 里点亮）：32-79 壁纸渐变，80 工具条底，81 按钮 */
#define PAL_GRAD  32
#define N_GRAD    48
#define C_BAR     80
#define C_BTN     81

/* 底条高度：v1.59 从 12 加到 16，13px 中文字库才放得下 */
#define TB_H      16

static u8 rtc(int reg) { outb(0x70, (u8)reg); return inb(0x71); }
static int bcd(int v)  { return (v & 0x0F) + (v >> 4) * 10; }

static void fill(int x0, int y0, int x1, int y1, u8 c) {
    gfx_fill(x0, y0, x1, y1, c);
}

static void draw_toolbar(void);          /* 底条：paint_below/art_show 先用 */
static void draw_desktop(void);          /* 整个桌面：art_show 先用 */

/* 画字：ASCII 用 8x8 字体（宽 8），汉字用 12x13 中文字库（宽 12）；
 * bg<0 表示透明（不盖壁纸）。支持 UTF-8 混排。 */
static void draw_text(int x, int y, const char *s, u8 fg, int bg) {
    while (*s) {
        if ((u8)*s < 0x80) {              /* ASCII：8x8 点阵 */
            u8 *g = FONT + (u8)*s * 8;
            for (int r = 0; r < 8; r++)
                for (int b = 0; b < 8; b++)
                    if (bg >= 0 || ((g[r] >> (7 - b)) & 1))
                        gfx_putpixel(x + b, y + r,
                            (g[r] >> (7 - b)) & 1 ? fg : (u8)bg);
            s++; x += 8;
        } else {                          /* 三字节 UTF-8 汉字 */
            u32 cp = ((u32)(s[0] & 0x0F) << 12) |
                     ((u32)(s[1] & 0x3F) << 6) | (u32)(s[2] & 0x3F);
            int idx = cn_font_find(cp);
            for (int r = 0; r < 13; r++) {
                u16 bits = idx >= 0 ?
                    ((u16)cn_font[idx].bits[r*2] << 8) | cn_font[idx].bits[r*2+1] : 0;
                for (int c = 0; c < 12; c++) {
                    int on = idx >= 0 && ((bits >> (11 - c)) & 1);
                    /* 没字画空心框占位，一眼看出字库缺字 */
                    int box = idx < 0 && (r == 0 || r == 12 || c == 0 || c == 11);
                    if (on || box || bg >= 0)
                        gfx_putpixel(x + c, y + r, (on || box) ? fg : (u8)bg);
                }
            }
            s += 3; x += 12;
        }
    }
}

/* ---- 鼠标光标：16x16 箭头，画前存底、擦时还原 ---- */

static int cur_x, cur_y;                 /* 光标左上角（逻辑坐标） */
/* save/restore 按 设备像素 存：16x16 逻辑 × gfx_scale^2(=2²) = 1024 格。
 * v1.59 教训：原 [16*16] 只有 256 格，每次画光标越界多写 3KB，
 * 把邻近静态变量踩烂，点「开始」即页崩（cr2=垃圾指针，cli+hlt）。 */
static u32  cur_under[16 * 16 * 2 * 2];
static int  cur_on;                      /* 当前是否已画在屏上 */

static void cursor_draw(void) {
    if (cur_on) return;
    gfx_save_rect(cur_x, cur_y, 16, 16, cur_under);
    /* 三角形实心箭头（白底黑边） */
    for (int r = 0; r < 12; r++) {
        int wdt = r < 8 ? r + 1 : (r < 11 ? 10 - r : 0);
        for (int c = 0; c <= wdt && c < 16; c++) {
            int edge = (c == wdt || c == 0 || r == 0);
            gfx_putpixel(cur_x + c, cur_y + r, edge ? 0 : 15);
            if (c == wdt) break;
        }
    }
    cur_on = 1;
}

static void cursor_erase(void) {
    if (!cur_on) return;
    gfx_restore_rect(cur_x, cur_y, 16, 16, cur_under);
    cur_on = 0;
}

/* ---- 壁纸：MFS 8 位色原图，或默认渐变 ---- */

static u8 *wp_buf;                       /* kmalloc 的 960x540 像素 */
static int wp_n = -1;                    /* -1=渐变，1..10=裸盘 /wpN.raw（rawtab） */

int desktop_wallpaper(int n) {
    if (n <= 0) { wp_n = -1; return 0; } /* 0 = 回默认渐变 */
    if (n > 10) return -3;
    if (!wp_buf) {
        wp_buf = kmalloc((u32)(gfx_w * gfx_h));
        if (!wp_buf) return -2;
    }
    /* v1.59：壁纸改走裸盘 rawtab——MFS 数据区 4MB 装不下 10 张 507KB
     * 原图（10 张要 5.3MB），每张 1013 扇区放在 WP_RAW_LBA 起。
     * 前 1012 扇区整读进 wp_buf，末扇区只拷有效的 256 字节。 */
    u32 base = WP_RAW_LBA + (u32)(n - 1) * WP_RAW_SECTORS;
    if (ata_read_sectors(base, WP_RAW_SECTORS - 1, wp_buf)) return -1;
    static u8 wp_lastsec[512];
    if (ata_read_sectors(base + WP_RAW_SECTORS - 1, 1, wp_lastsec)) return -1;
    {
        u8 *dst = (u8 *)wp_buf + (u32)(WP_RAW_SECTORS - 1) * 512;
        u32 tail = (u32)gfx_w * gfx_h - (WP_RAW_SECTORS - 1) * 512;   /* 256 字节 */
        for (u32 i = 0; i < tail; i++) dst[i] = wp_lastsec[i];
    }
    wp_n = n;
    return 0;
}

/* 在矩形内铺背景：有壁纸贴壁纸，没有画渐变（渐变只依赖 y） */
static void paint_bg(int x0, int y0, int x1, int y1) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > FB_W - 1) x1 = FB_W - 1;
    if (y1 > FB_H - TB_H - 1) y1 = FB_H - TB_H - 1;
    if (x0 > x1 || y0 > y1) return;
    if (wp_buf && wp_n > 0) {
        for (int y = y0; y <= y1; y++) {
            const u8 *row = wp_buf + (long)y * FB_W;
            for (int x = x0; x <= x1; x++) gfx_putpixel(x, y, row[x]);
        }
    } else {
        for (int y = y0; y <= y1; y++) {
            u8 c = PAL_GRAD + y * N_GRAD / (FB_H - TB_H);
            for (int x = x0; x <= x1; x++) gfx_putpixel(x, y, c);
        }
    }
}

static void draw_wallpaper(void) {
    paint_bg(0, 0, FB_W - 1, FB_H - TB_H - 1);
    draw_text(200, 8, console_cn_on() ? "迷你系统" : "MiniOS", 15, -1);
}

/* ---- 图标 ---- */

#define ICON_W 32
#define ICON_H 24
struct icon { int x, y; };

static struct icon icons[3] = {
    { 16, 16 }, { 16, 64 }, { 16, 112 }
};

/* 图标名按语言挑：中文 2 字宽 24，x+4 正好在 32 宽图标下居中 */
static const char *icon_label(int i) {
    static const char *en[3] = { "art", "shell", "about" };
    static const char *cn[3] = { "绘画", "终端", "关于" };
    return console_cn_on() ? cn[i] : en[i];
}

static void draw_icon(int i) {
    int x = icons[i].x, y = icons[i].y;
    if (i == 0) {                    /* art：彩色马赛克小图 */
        for (int r = 0; r < ICON_H; r++)
            for (int c = 0; c < ICON_W; c++)
                gfx_putpixel(x + c, y + r,
                    PAL_GRAD + ((c / 4 * 5 + r / 4 * 9) % N_GRAD));
    } else if (i == 1) {             /* shell：黑窗白框 >_ */
        fill(x, y, x + ICON_W - 1, y + ICON_H - 1, 15);
        fill(x + 1, y + 1, x + ICON_W - 2, y + ICON_H - 2, 0);
        draw_text(x + 6, y + 8, ">_", 15, 0);
    } else {                         /* about：白纸蓝 i */
        fill(x, y, x + ICON_W - 1, y + ICON_H - 1, 0);
        fill(x + 1, y + 1, x + ICON_W - 2, y + ICON_H - 2, 15);
        draw_text(x + 12, y + 8, "i", 1, 15);
    }
    draw_text(x + 4, y + ICON_H + 2, icon_label(i), 15, -1);
}

static void draw_icons(void) {
    for (int i = 0; i < 3; i++) draw_icon(i);
}

/* ---- 窗口管理：数组顺序就是叠放次序，越靠后越在上 ---- */

#define MAX_WIN   4
#define TITLE_H   14
enum { WT_ABOUT = 0, WT_TASK, WT_TERM };

struct win {
    int used, type, x, y, w, h;
};
static struct win wins[MAX_WIN];

static const char *win_title(int type) {
    if (type == WT_TASK) return console_cn_on() ? "任务管理器" : "Tasks";
    if (type == WT_TERM) return console_cn_on() ? "终端" : "Terminal";
    return console_cn_on() ? "关于迷你系统" : "About";
}

static int win_default_wh(int type, int *w, int *h) {
    if (type == WT_TASK) { *w = 250; *h = 170; return 0; }
    if (type == WT_TERM) { *w = 480; *h = 320; return 0; }
    *w = 200; *h = 80; return 0;
}

/* 开一个窗（同类型已开就置顶），返回窗指针或 0（满了） */
static struct win *win_open(int type) {
    for (int i = 0; i < MAX_WIN; i++)
        if (wins[i].used && wins[i].type == type) {
            struct win *hit = &wins[i];
            struct win last = wins[MAX_WIN - 1];
            for (int j = MAX_WIN - 1; j > i; j--) wins[j] = wins[j - 1];
            wins[MAX_WIN - 1] = *hit;
            (void)last;
            return &wins[MAX_WIN - 1];
        }
    for (int i = 0; i < MAX_WIN; i++)
        if (!wins[i].used) {
            int w, h;
            win_default_wh(type, &w, &h);
            wins[i].used = 1; wins[i].type = type;
            wins[i].x = 60 + i * 24; wins[i].y = 50 + i * 20;
            wins[i].w = w; wins[i].h = h;
            return &wins[i];
        }
    return 0;
}

static void win_close(struct win *w) { w->used = 0; }

/* 点中从上往下第一扇窗（含标题条），没有 -1 */
static int win_hit(int mx, int my) {
    for (int i = MAX_WIN - 1; i >= 0; i--) {
        if (!wins[i].used) continue;
        if (mx >= wins[i].x && mx < wins[i].x + wins[i].w &&
            my >= wins[i].y && my < wins[i].y + wins[i].h) return i;
    }
    return -1;
}

/* 把 i 号窗挪到数组末尾（置顶） */
static void win_raise(int i) {
    struct win top = wins[i];
    for (int j = MAX_WIN - 1; j > i; j--) wins[j] = wins[j - 1];
    wins[MAX_WIN - 1] = top;
}

/* ---- 任务管理器窗口内容 ---- */

#define TASK_ROWS 9

static void task_row_rect(struct win *w, int row, int *x0, int *y0,
                          int *x1, int *y1) {
    *x0 = w->x + 8;               *y0 = w->y + TITLE_H + 4 + row * 14;
    *x1 = *x0 + w->w - 16;        *y1 = *y0 + 12;
}

static void task_draw(struct win *w) {
    int row = 0;
    for (int i = 0; i < 32 && row < TASK_ROWS; i++) {
        const char *name; int prio, running;
        if (!sched_info(i, &name, &prio, &running)) continue;
        int x0, y0, x1, y1;
        task_row_rect(w, row, &x0, &y0, &x1, &y1);
        /* 行文字：任务号 名字 优先级 */
        char num[4] = { (char)('0' + i / 10), (char)('0' + i % 10), ' ', 0 };
        draw_text(x0, y0, num, running ? 2 : 0, 15);
        draw_text(x0 + 24, y0, name ? name : "?", 0, 15);
        draw_text(x0 + 96, y0, running ? "!run" : "ready", 8, 15);
        /* 收任务按钮（系统任务 0/1 没有按钮，画灰条占位） */
        if (i >= 2) {
            fill(x1 - 22, y0 - 1, x1, y1, 4);
            draw_text(x1 - 20, y0 + 1, "x", 15, 4);
        } else {
            draw_text(x1 - 20, y0 + 1, "-", 8, 15);
        }
        row++;
    }
    if (row == 0)
        draw_text(w->x + 12, w->y + TITLE_H + 8, "no tasks", 8, 15);
}

/* 点了任务行右边的 x？命中返回任务号，没有 -1 */
static int task_hit_kill(struct win *w, int mx, int my) {
    int row = 0;
    for (int i = 0; i < 32 && row < TASK_ROWS; i++) {
        const char *name; int prio, running;
        if (!sched_info(i, &name, &prio, &running)) continue;
        int x0, y0, x1, y1;
        task_row_rect(w, row, &x0, &y0, &x1, &y1);
        if (i >= 2 && mx >= x1 - 22 && mx <= x1 && my >= y0 - 1 && my <= y1)
            return i;
        row++;
    }
    return -1;
}

/* ---- v1.67：终端窗口——图形界面里直接打命令 ----
 * 点桌面「终端」图标开窗：黑底白字，底部一行输入，回车执行，
 * 输出用 console_capture 接住画进窗里。Esc 关窗；没开终端窗时
 * 按任意键仍退出桌面回全屏命令行。 */

#define TERM_COLS 60
#define TERM_LINES 40
#define TERM_LH   14          /* 行高，跟任务管理器一致 */

static char term_hist[TERM_LINES][TERM_COLS + 1];   /* 输出历史（环形） */
static int  term_hcount = 0;
static char term_input[TERM_COLS + 1];              /* 正在打的命令 */
static int  term_len = 0;

static struct win *term_top(void) {
    for (int i = MAX_WIN - 1; i >= 0; i--)
        if (wins[i].used && wins[i].type == WT_TERM) return &wins[i];
    return 0;
}

static void term_push(const char *s) {
    char *dst = term_hist[term_hcount % TERM_LINES];
    int i = 0;
    while (s[i] && i < TERM_COLS) { dst[i] = s[i]; i++; }
    dst[i] = 0;
    term_hcount++;
}

static void term_draw(struct win *w) {
    int x0 = w->x + 6;
    int y0 = w->y + TITLE_H + 4;
    fill(w->x + 1, y0 - 2, w->x + w->w - 2, w->y + w->h - 2, 0);
    int rows = (w->h - TITLE_H - 10) / TERM_LH;
    if (rows < 2) rows = 2;
    int avail = rows - 1;                 /* 最后一行留给输入 */
    int start = term_hcount > avail ? term_hcount - avail : 0;
    for (int i = start; i < term_hcount && (i - start) < avail; i++)
        draw_text(x0, y0 + (i - start) * TERM_LH,
                  term_hist[i % TERM_LINES], 0, 15);
    /* 输入行：> 内容 _（_ 当光标） */
    char inl[TERM_COLS + 4];
    inl[0] = '>'; inl[1] = ' ';
    int k = 0;
    while (term_input[k] && k < TERM_COLS - 2) { inl[2 + k] = term_input[k]; k++; }
    inl[2 + k] = '_'; inl[3 + k] = 0;
    draw_text(x0, y0 + avail * TERM_LH, inl, 0, 15);
}

static void term_exec(void) {
    if (term_len == 0) return;
    term_push(term_input);                /* 命令本身也进历史 */
    static char out[1536];
    shell_run_capture(term_input, out, (int)sizeof out);
    char *p = out;
    while (*p) {                          /* 按行拆开画进窗，超宽截断 */
        int n = 0;
        while (p[n] && p[n] != '\n' && n < TERM_COLS) n++;
        char save = p[n];
        p[n] = 0;
        term_push(p);
        p[n] = save;
        if (save == '\n') p += n + 1;
        else break;
    }
    term_len = 0;
    term_input[0] = 0;
}

static void term_key(int kc) {
    if (kc == '\n') { term_exec(); return; }
    if (kc == '\b' || kc == 127) {
        if (term_len > 0) term_input[--term_len] = 0;
        return;
    }
    if (kc == 27) {                       /* Esc：关窗回桌面 */
        struct win *w = term_top();
        if (w) w->used = 0;
        return;
    }
    if (kc >= 32 && kc < 127 && term_len < TERM_COLS) {
        term_input[term_len++] = (char)kc;
        term_input[term_len] = 0;
    }
}

/* ---- 窗口绘制 ---- */

static void win_draw(struct win *w) {
    int x = w->x, y = w->y, ww = w->w, wh = w->h;
    fill(x, y, x + ww - 1, y + wh - 1, 0);
    fill(x + 1, y + 1, x + ww - 2, y + wh - 2, 15);
    fill(x + 1, y + 1, x + ww - 2, y + TITLE_H, 1);          /* 标题条 */
    draw_text(x + 6, y + 3, win_title(w->type), 15, 1);
    /* 右上角关闭钮 */
    fill(x + ww - 15, y + 2, x + ww - 3, y + TITLE_H - 1, 4);
    draw_text(x + ww - 12, y + 3, "x", 15, 4);

    if (w->type == WT_TASK) {
        task_draw(w);
        return;
    }
    if (w->type == WT_TERM) {
        term_draw(w);
        return;
    }
    /* 关于窗 */
    if (console_cn_on()) {
        draw_text(x + 12, y + 24, "迷你系统 v1.59 桌面", 0, 15);
        draw_text(x + 12, y + 38, "1080P 高分屏", 0, 15);
        draw_text(x + 12, y + 52, "拖标题条移动 点外不动", 8, 15);
    } else {
        draw_text(x + 12, y + 24, "MiniOS v1.59 desktop", 0, 15);
        draw_text(x + 12, y + 38, "high-res framebuffer", 0, 15);
        draw_text(x + 12, y + 52, "drag title bar to move", 8, 15);
    }
}

/* 重画窗底下的一切（拖动/关闭时用）：壁纸 + 图标 + 更低的窗 + 底条 */
static void paint_below(int idx) {
    struct win *w = &wins[idx];
    paint_bg(w->x, w->y, w->x + w->w - 1, w->y + w->h - 1);
    for (int i = 0; i < 3; i++) {        /* 相交的图标连标签整个重画 */
        int ix = icons[i].x, iy = icons[i].y;
        if (ix < w->x + w->w && ix + ICON_W > w->x &&
            iy < w->y + w->h && iy + ICON_H + 15 > w->y)
            draw_icon(i);
    }
    for (int i = 0; i < idx; i++) {      /* 更低的窗按次序补画 */
        if (!wins[i].used) continue;
        struct win *u = &wins[i];
        if (u->x < w->x + w->w && u->x + u->w > w->x &&
            u->y < w->y + w->h && u->y + u->h > w->y)
            win_draw(u);
    }
    if (w->y + w->h > FB_H - TB_H) draw_toolbar();
    if (w->x < 280 && w->x + w->w > 200 && w->y < 22)
        draw_text(200, 8, console_cn_on() ? "迷你系统" : "MiniOS", 15, -1);
}

/* ---- 底条：开始按钮 + 窗口按钮 + 时钟 ---- */

/* v1.89.77：时钟改走时区模块——rtc_wall_secs（CMOS=UTC）+ 时区偏移
 * （默认北京 UTC+8）+ 日期一并显示 "YYYY-MM-DD HH:MM:SS"（19 字符）。 */
static char clk_str[20] = "1970-01-01 00:00:00";

#define START_X0  2
#define START_X1  42
#define TB_BTN_Y0 (FB_H - TB_H + 1)
#define TB_BTN_Y1 (FB_H - 3)

static void read_clock(void) {
    tz_render(rtc_wall_secs(), clk_str);   /* v1.89.77：时区换算+日期 */
}

static void draw_toolbar(void) {
    fill(0, FB_H - TB_H, FB_W - 1, FB_H - 1, C_BAR);
    fill(START_X0, TB_BTN_Y0, START_X1, TB_BTN_Y1, C_BTN);   /* 开始 */
    draw_text(START_X0 + 6, FB_H - TB_H + 1, console_cn_on() ? "开始" : "start", 0, C_BTN);
    /* 每扇开着的窗一个切换按钮 */
    int k = 0;
    for (int i = 0; i < MAX_WIN; i++) {
        if (!wins[i].used) continue;
        int bx0 = 48 + k * 56, bx1 = bx0 + 52;
        fill(bx0, TB_BTN_Y0, bx1, TB_BTN_Y1, C_BTN);
        draw_text(bx0 + 4, FB_H - TB_H + 1,
                  wins[i].type == WT_TASK ? "任务" :
                  wins[i].type == WT_TERM ? "终端" : "关于", 0, C_BTN);
        k++;
    }
    draw_text(FB_W - 4 - 152, FB_H - TB_H + 1, clk_str, 15, C_BAR);
}

/* 底条窗口按钮命中：返回窗下标，没有 -1 */
static int taskbar_hit(int mx, int my) {
    if (my < TB_BTN_Y0 || my > TB_BTN_Y1) return -1;
    if (mx >= START_X0 && mx <= START_X1) return -2;         /* 开始按钮 */
    int k = 0;
    for (int i = 0; i < MAX_WIN; i++) {
        if (!wins[i].used) continue;
        int bx0 = 48 + k * 56, bx1 = bx0 + 52;
        if (mx >= bx0 && mx <= bx1) return i;
        k++;
    }
    return -1;
}

/* ---- 开始菜单（含壁纸子菜单） ---- */

#define MENU_W     112
#define MENU_ITEM  16
#define MENU_N     5          /* v1.89.77：4→5，加「时区」 */
#define WP_N       11            /* 默认渐变 + 10 张 */
#define TZ_COLS    2
#define TZ_ROWS    ((tz_count + TZ_COLS - 1) / TZ_COLS)

static int g_exit_desktop = 0;
int desktop_exit_key = -1;   /* v1.67：退桌面按的那个键，交给 shell 接着用 */

static void draw_menu_box(int x0, int y0, int n, int hover) {
    int y1 = y0 + n * MENU_ITEM + 3;
    fill(x0, y0, x0 + MENU_W, y1, 0);
    fill(x0 + 1, y0 + 1, x0 + MENU_W - 1, y1 - 1, 15);
    for (int i = 0; i < n; i++) {
        int iy = y0 + 2 + i * MENU_ITEM;
        if (i == hover) fill(x0 + 2, iy, x0 + MENU_W - 2, iy + MENU_ITEM - 2, 1);
        int ty = iy + 2;
        switch (i) {
        /* v1.59 教训：原来 fg 写死 15，未悬停时 bg 也是 15（白底白字），
         * 菜单弹出来但四个项目全隐形。未悬停改黑字。 */
        case 0: draw_text(x0 + 8, ty, console_cn_on() ? "任务管理器" : "Tasks",    i == hover ? 15 : 0, i == hover ? 1 : 15); break;
        case 1: draw_text(x0 + 8, ty, console_cn_on() ? "关于" :       "About",    i == hover ? 15 : 0, i == hover ? 1 : 15); break;
        case 2: draw_text(x0 + 8, ty, console_cn_on() ? "壁纸" :       "Wallpaper", i == hover ? 15 : 0, i == hover ? 1 : 15); break;
        case 3: draw_text(x0 + 8, ty, console_cn_on() ? "时区" :       "Timezone",  i == hover ? 15 : 0, i == hover ? 1 : 15); break;
        case 4: draw_text(x0 + 8, ty, console_cn_on() ? "终端" :       "Shell",     i == hover ? 15 : 0, i == hover ? 1 : 15); break;
        }
    }
}

static void draw_wp_menu(int x0, int y0, int hover) {
    int y1 = y0 + WP_N * MENU_ITEM + 3;
    fill(x0, y0, x0 + MENU_W, y1, 0);
    fill(x0 + 1, y0 + 1, x0 + MENU_W - 1, y1 - 1, 15);
    for (int i = 0; i < WP_N; i++) {
        int iy = y0 + 2 + i * MENU_ITEM;
        if (i == hover) fill(x0 + 2, iy, x0 + MENU_W - 2, iy + MENU_ITEM - 2, 1);
        int ty = iy + 2;
        if (i == 0) draw_text(x0 + 8, ty, console_cn_on() ? "默认渐变" : "Gradient", i == hover ? 15 : 0, i == hover ? 1 : 15);
        else {
            char lbl[24]; int p = 0;
            const char *pre = console_cn_on() ? "壁纸 " : "Wall ";
            while (*pre) lbl[p++] = *pre++;
            if (i >= 10) lbl[p++] = '1';
            lbl[p++] = (char)('0' + i % 10);
            lbl[p] = 0;
            draw_text(x0 + 8, ty, lbl, i == hover ? 15 : 0, i == hover ? 1 : 15);
        }
    }
}

/* v1.89.77：时区子菜单——双列（TZ_COLS×TZ_ROWS），当前时区打头标 */
static void draw_tz_menu(int x0, int y0, int hcol, int hrow) {
    int y1 = y0 + TZ_ROWS * MENU_ITEM + 3;
    fill(x0, y0, x0 + TZ_COLS * (MENU_W + 2), y1, 0);
    for (int c = 0; c < TZ_COLS; c++) {
        int cx0 = x0 + c * (MENU_W + 2);
        fill(cx0, y0, cx0 + MENU_W, y1, 0);
        fill(cx0 + 1, y0 + 1, cx0 + MENU_W - 1, y1 - 1, 15);
        for (int r = 0; r < TZ_ROWS; r++) {
            int idx = c * TZ_ROWS + r;
            if (idx >= tz_count) break;
            int iy = y0 + 2 + r * MENU_ITEM;
            int hov = (c == hcol && r == hrow);
            if (hov) fill(cx0 + 2, iy, cx0 + MENU_W - 2, iy + MENU_ITEM - 2, 1);
            char lbl[24];
            const char *s = tz_label(idx, lbl);
            /* 当前时区加 '>' 头标 */
            char item[26];
            int p = 0;
            if (idx == tz_current) item[p++] = '>';
            while (*s) item[p++] = *s++;
            item[p] = 0;
            draw_text(cx0 + 8, iy + 2, item, hov ? 15 : 0, hov ? 1 : 15);
        }
    }
}

/* 菜单模态循环：点外面收摊，点项目干活。返回是否点了「终端」 */
static int start_menu(void) {
    int mx0 = START_X0, my0 = FB_H - TB_H - MENU_N * MENU_ITEM - 6;
    int wp_open = 0, wp_hover = -1, hover = -1;
    int wp_x0 = mx0 + MENU_W + 2, wp_y0 = my0 + 2 + 2 * MENU_ITEM;
    /* v1.89.77：时区子菜单（对齐「时区」行，放不下就贴底条上沿） */
    int tz_open = 0, tz_hc = -1, tz_hr = -1;
    int tz_x0 = mx0 + MENU_W + 2;
    int tz_y0 = my0 + 2 + 3 * MENU_ITEM;
    {
        int th = TZ_ROWS * MENU_ITEM + 3;
        if (tz_y0 + th > FB_H - TB_H - 2) tz_y0 = FB_H - TB_H - 2 - th;
    }

    while (mouse_btn() & 1) { mouse_poll(); }        /* 等开菜单这次松手 */
    draw_menu_box(mx0, my0, MENU_N, -1);

    for (;;) {
        mouse_poll();
        int dx, dy;
        mouse_delta(&dx, &dy);
        int b = mouse_btn();
        if (dx || dy) {
            cursor_erase();
            cur_x += dx; cur_y += dy;
            if (cur_x < 0) cur_x = 0;
            if (cur_x > FB_W - 16) cur_x = FB_W - 16;
            if (cur_y < 0) cur_y = 0;
            /* v1.59 修复：原 FB_H-28 让光标尖永远够不着底条（命中区
             * 525~537），开始按钮成了装饰；放宽到 FB_H-12，配合
             * gfx_save/restore_rect 的裁剪，贴边也不越界。 */
            if (cur_y > FB_H - 12) cur_y = FB_H - 12;
            /* 重画菜单（小盒子，直接重画不心疼） */
            draw_menu_box(mx0, my0, MENU_N, -1);
            hover = -1;
            if (cur_x >= mx0 && cur_x <= mx0 + MENU_W &&
                cur_y >= my0 && cur_y <= my0 + MENU_N * MENU_ITEM + 3) {
                hover = (cur_y - my0 - 2) / MENU_ITEM;
                if (hover < 0 || hover >= MENU_N) hover = -1;
            }
            draw_menu_box(mx0, my0, MENU_N, hover);
            if (wp_open) {
                wp_hover = -1;
                if (cur_x >= wp_x0 && cur_x <= wp_x0 + MENU_W &&
                    cur_y >= wp_y0 && cur_y <= wp_y0 + WP_N * MENU_ITEM + 3) {
                    wp_hover = (cur_y - wp_y0 - 2) / MENU_ITEM;
                    if (wp_hover < 0 || wp_hover >= WP_N) wp_hover = -1;
                }
                draw_wp_menu(wp_x0, wp_y0, wp_hover);
            }
            if (tz_open) {
                tz_hc = tz_hr = -1;
                if (cur_x >= tz_x0 && cur_x < tz_x0 + TZ_COLS * (MENU_W + 2) &&
                    cur_y >= tz_y0 && cur_y <= tz_y0 + TZ_ROWS * MENU_ITEM + 3) {
                    tz_hc = (cur_x >= tz_x0 + MENU_W + 2) ? 1 : 0;
                    tz_hr = (cur_y - tz_y0 - 2) / MENU_ITEM;
                    if (tz_hr < 0 || tz_hr >= TZ_ROWS) tz_hr = -1;
                    if (tz_hc * TZ_ROWS + tz_hr >= tz_count) tz_hr = -1;
                }
                draw_tz_menu(tz_x0, tz_y0, tz_hc, tz_hr);
            }
            cursor_draw();
        }
        if ((b & 1)) {
            /* 时区子菜单先判（叠在主菜单右边） */
            if (tz_open && cur_x >= tz_x0 && cur_x < tz_x0 + TZ_COLS * (MENU_W + 2) &&
                cur_y >= tz_y0 && cur_y <= tz_y0 + TZ_ROWS * MENU_ITEM + 3) {
                int c = (cur_x >= tz_x0 + MENU_W + 2) ? 1 : 0;
                int r = (cur_y - tz_y0 - 2) / MENU_ITEM;
                int pick = c * TZ_ROWS + r;
                if (r >= 0 && r < TZ_ROWS && pick >= 0 && pick < tz_count) {
                    tz_current = pick;           /* 换时区，时钟下一秒刷新 */
                    while (mouse_btn() & 1) { mouse_poll(); }
                    return 0;
                }
            } else if (wp_open && cur_x >= wp_x0 && cur_x <= wp_x0 + MENU_W &&
                       cur_y >= wp_y0 && cur_y <= wp_y0 + WP_N * MENU_ITEM + 3) {
                int pick = (cur_y - wp_y0 - 2) / MENU_ITEM;
                if (pick >= 0 && pick < WP_N) {
                    desktop_wallpaper(pick);     /* 0=回渐变 */
                    while (mouse_btn() & 1) { mouse_poll(); }
                    return 0;
                }
            } else if (cur_x >= mx0 && cur_x <= mx0 + MENU_W &&
                       cur_y >= my0 && cur_y <= my0 + MENU_N * MENU_ITEM + 3) {
                int pick = (cur_y - my0 - 2) / MENU_ITEM;
                while (mouse_btn() & 1) { mouse_poll(); }
                if (pick == 0) { win_open(WT_TASK); return 0; }
                if (pick == 1) { win_open(WT_ABOUT); return 0; }
                if (pick == 2 && !wp_open) { wp_open = 1; draw_wp_menu(wp_x0, wp_y0, -1); cursor_draw(); continue; }
                if (pick == 3 && !tz_open) { tz_open = 1; draw_tz_menu(tz_x0, tz_y0, -1, -1); cursor_draw(); continue; }
                if (pick == 4) { return 1; }     /* 终端：退出桌面 */
                continue;
            }
            /* 点外面：收摊 */
            while (mouse_btn() & 1) { mouse_poll(); }
            return 0;
        }
        if (kbd_getchar() >= 0) return 0;
    }
}

/* ---- art 全屏动画（借 shell.c 的画法，这里独立一份） ---- */

static u8 col1[GFX_MAX_W], col2[GFX_MAX_W], row1[GFX_MAX_H], row2[GFX_MAX_H];

static void art_frame(int cx, int cy) {
    for (int x = 0; x < FB_W; x++) {
        int d = x - cx;       col1[x] = (u8)((d * d) >> 5);
        d = FB_W - 1 - x - cx; col2[x] = (u8)((d * d) >> 5);
    }
    for (int y = 0; y < FB_H; y++)
        row1[y] = row2[y] = (u8)(((y - cy) * (y - cy)) >> 5);
    for (int y = 0; y < FB_H; y++) {
        u8 r1 = row1[y], r2 = row2[y];
        for (int x = 0; x < FB_W; x++)
            gfx_putpixel(x, y, (u8)((col1[x] + r1 + col2[x] + r2) >> 5));
    }
}

static void art_show(void) {
    int cx = FB_W / 4, cy = FB_H / 2, dx = 3, dy = 2;
    u32 start = sys_ticks;
    while (mouse_btn() & 1) { mouse_poll(); }        /* 先等开图这次点击松手 */
    while (sys_ticks - start < 2000) {
        cx += dx; cy += dy;
        if (cx < 20 || cx > FB_W - 21) { dx = -dx; cx += 2 * dx; }
        if (cy < 20 || cy > FB_H - 21) { dy = -dy; cy += 2 * dy; }
        art_frame(cx, cy);
        mouse_poll();
        if (kbd_getchar() >= 0 || (mouse_btn() & 1)) break;
    }
    while (mouse_btn() & 1) { mouse_poll(); }        /* 等松开 */
    draw_desktop();
}

/* ---- 整屏重画：壁纸 + 图标 + 窗（按叠放序）+ 底条 ---- */

static void draw_desktop(void) {
    draw_wallpaper();
    draw_icons();
    for (int i = 0; i < MAX_WIN; i++)
        if (wins[i].used) win_draw(&wins[i]);
    read_clock();
    draw_toolbar();
}

/* ---- 主循环 ---- */

void desktop_run(void) {
    /* v1.89.88 [dr]：desktop_run 入口抓现行——r18993a 定谳 pid=45 被劫持
     * 在 desktop_run↔mouse_poll 活循环，但 [xs] 全窗零命中（user.asm 两条
     * 退出路径排除）。此处打进环者身份 + 调用点返回地址：ret 落 shell.c
     * 两调用点=正常路径；pid=45 且 ret 野=劫持入口锁定。 */
    serial_puts("[dr] pid=");
    serial_putint(proc_cur_pid());
    serial_puts(" ret=");
    serial_puthex64((u64)__builtin_return_address(0));
    serial_puts("\n");
    cur_x = FB_W / 2; cur_y = FB_H / 2;  /* 重进桌面光标回正 */
    console_hold(1);                     /* 心跳别往桌面上糊字 */
    mouse_init();
    g_exit_desktop = 0;
    for (int i = 0; i < MAX_WIN; i++) wins[i].used = 0;
    draw_desktop();
    cursor_draw();                       /* 光标先亮出来 */

    /* v1.57：开机自动进桌面，先排干键盘队列里开机期间的残留字节，
     * 别让一个杂散键把刚亮的桌面秒退（qmon 空命令回车教训） */
    while (kbd_getchar() >= 0) {}

    int lbtn = 0;
    u8 last_s = 0;
    for (;;) {
        mouse_poll();                    /* 轮询鼠标（IRQ12 不靠了） */
        int dx, dy;
        mouse_delta(&dx, &dy);
        if (dx || dy) {
            cursor_erase();
            cur_x += dx; cur_y += dy;
            if (cur_x < 0) cur_x = 0;
            if (cur_x > FB_W - 16) cur_x = FB_W - 16;
            if (cur_y < 0) cur_y = 0;
            /* v1.59 修复：原 FB_H-28 让光标尖永远够不着底条（命中区
             * 525~537），开始按钮成了装饰；放宽到 FB_H-12，配合
             * gfx_save/restore_rect 的裁剪，贴边也不越界。 */
            if (cur_y > FB_H - 12) cur_y = FB_H - 12;
            cursor_draw();
        }
        int b = mouse_btn();
        if ((b & 1) && !lbtn) {          /* 左键按下沿 */
            int tb = taskbar_hit(cur_x, cur_y);
            if (tb == -2) {              /* 开始 */
                cursor_erase();
                if (start_menu()) g_exit_desktop = 1;
                draw_desktop();
                cursor_draw();
                if (g_exit_desktop) break;
            } else if (tb >= 0) {        /* 底条窗口按钮：置顶重画 */
                win_raise(tb);
                draw_desktop();
                cursor_draw();
            } else {
                int hit = win_hit(cur_x, cur_y);
                if (hit >= 0) {
                    int last_used = -1;
                    for (int i = MAX_WIN - 1; i >= 0; i--)
                        if (wins[i].used) { last_used = i; break; }
                    if (hit != last_used) {          /* 点了不是最前的：置顶 */
                        win_raise(hit);
                        draw_desktop();
                        cursor_draw();
                    } else {
                        struct win *w = &wins[hit];
                    /* 关闭钮 */
                    if (cur_x >= w->x + w->w - 15 && cur_x <= w->x + w->w - 3 &&
                        cur_y >= w->y + 2 && cur_y < w->y + TITLE_H) {
                        win_close(w);
                        draw_desktop();
                        cursor_draw();
                    }
                    /* 标题条：进拖动小循环 */
                    else if (cur_y < w->y + TITLE_H + 2) {
                        int ox = cur_x - w->x, oy = cur_y - w->y;
                        for (;;) {
                            mouse_poll();
                            int ddx, ddy;
                            mouse_delta(&ddx, &ddy);
                            if (ddx || ddy) {
                                cursor_erase();
                                cur_x += ddx; cur_y += ddy;
                                if (cur_x < 0) cur_x = 0;
                                if (cur_x > FB_W - 16) cur_x = FB_W - 16;
                                if (cur_y < 0) cur_y = 0;
                                /* v1.59 修复：原 FB_H-28 让光标尖永远够不着底条（命中区
             * 525~537），开始按钮成了装饰；放宽到 FB_H-12，配合
             * gfx_save/restore_rect 的裁剪，贴边也不越界。 */
            if (cur_y > FB_H - 12) cur_y = FB_H - 12;
                                paint_below(hit);
                                w->x = cur_x - ox; w->y = cur_y - oy;
                                if (w->x < 0) w->x = 0;
                                if (w->x > FB_W - w->w) w->x = FB_W - w->w;
                                if (w->y < 0) w->y = 0;
                                if (w->y > FB_H - TB_H - w->h) w->y = FB_H - TB_H - w->h;
                                win_draw(w);
                                cursor_draw();
                            }
                            if (!(mouse_btn() & 1)) break;
                            if (kbd_getchar() >= 0) break;
                        }
                        while (mouse_btn() & 1) { mouse_poll(); }
                    }
                    /* 任务管理器内容：点 x 收任务 */
                    else if (w->type == WT_TASK) {
                        int t = task_hit_kill(w, cur_x, cur_y);
                        if (t >= 0) { sched_kill(t); win_draw(w); cursor_draw(); }
                    }
                    }
                } else {
                    /* 桌面图标 */
                    int ihit = -1;
                    for (int i = 0; i < 3; i++) {
                        int x = icons[i].x, y = icons[i].y;
                        if (cur_x >= x && cur_x < x + ICON_W &&
                            cur_y >= y && cur_y < y + ICON_H + 10) ihit = i;
                    }
                    if (ihit == 0)      { cursor_erase(); art_show();   cursor_draw(); }
                    else if (ihit == 1) { win_open(WT_TERM); draw_desktop(); cursor_draw(); }
                    else if (ihit == 2) { win_open(WT_ABOUT); draw_desktop(); cursor_draw(); }
                }
            }
        }
        lbtn = b & 1;
        u8 s = rtc(0);                   /* 秒变了才重画时钟 */
        if (s != last_s) {
            last_s = s;
            read_clock();
            draw_text(FB_W - 4 - 152, FB_H - TB_H + 1, clk_str, 15, C_BAR);
        }
        int kc = kbd_getchar();
        if (kc >= 0) {
            struct win *tw = term_top();
            if (tw) {                       /* 终端窗开着：键盘归它 */
                term_key(kc);
                win_draw(tw);
                cursor_draw();
            } else {
                desktop_exit_key = kc;      /* 没终端窗：任意键回命令行 */
                break;
            }
        }
    }
    cursor_erase();
    console_hold(0);
    console_clear();
}
