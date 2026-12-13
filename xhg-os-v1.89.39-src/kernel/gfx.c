/* ============================================================
 * MiniOS v1.23 — 高分屏图形层（VBE 线性帧缓冲）
 * stage2 开机用 VBE 切好 32 位色模式，把帧缓冲地址/行距/宽高
 * 存在 0x5800。这里负责：
 *   1. 把帧缓冲所在的物理区段映射进内核（vm_map_device）；
 *   2. 维护一张 256 色逻辑调色板（色号 → 0xRRGGBB），
 *      老代码（console/desktop）继续用色号画图，观感不变；
 *   3. putpixel 自动放大 gfx_scale 倍——8x8 字体在高分屏上
 *      变 16x16，字大了一倍，看着不费眼。
 * ============================================================ */
#include "kernel.h"

/* stage2 存在 0x5800 的模式信息（布局与 stage2.asm 约定一致） */
struct vbe_stash {
    u32 fb_phys;
    u16 pitch;          /* 一行字节数 */
    u16 width;
    u16 height;
    u8  bpp;
};

u32  gfx_pal[256];      /* 逻辑色号 → 0xRRGGBB */
int  gfx_w, gfx_h;      /* 逻辑分辨率（除以放大倍数） */
int  gfx_scale = 2;     /* 每个逻辑像素放大的边长 */
int  gfx_ok = 0;        /* 0 = 没拿到高分屏（理论上到不了这） */

static u32 *fb;         /* 线性帧缓冲（32 位像素） */
static int  pitch_px;   /* 一行多少个像素 */

/* 逻辑色号 → 真实像素的写入口。越界直接丢弃（画图代码偶尔越界
 * 一两个像素，以前 320x200 撞的是 VGA 显存隔壁，现在撞的是
 * 真实内存，必须拦住） */
void gfx_putpixel(int x, int y, u8 idx) {
    if (!gfx_ok) return;
    if ((unsigned)x >= (unsigned)gfx_w || (unsigned)y >= (unsigned)gfx_h) return;
    u32 c = gfx_pal[idx];
    int px = x * gfx_scale, py = y * gfx_scale;
    for (int r = 0; r < gfx_scale; r++) {
        u32 *line = fb + (long)(py + r) * pitch_px + px;
        for (int k = 0; k < gfx_scale; k++) line[k] = c;
    }
}

/* 矩形填充：一行一行铺 */
void gfx_fill(int x0, int y0, int x1, int y1, u8 idx) {
    if (!gfx_ok) return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= gfx_w) x1 = gfx_w - 1;
    if (y1 >= gfx_h) y1 = gfx_h - 1;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++)
            gfx_putpixel(x, y, idx);
}

/* 整屏刷成 0 号色（黑） */
void gfx_clear(void) {
    if (!gfx_ok) return;
    u32 c = gfx_pal[0];
    int w = gfx_w * gfx_scale, h = gfx_h * gfx_scale;
    for (int y = 0; y < h; y++) {
        u32 *line = fb + (long)y * pitch_px;
        for (int x = 0; x < w; x++) line[x] = c;
    }
}

/* 整屏横向滚动 n 个逻辑像素行（console 上滚用）：
 * 直接在真实帧缓冲上整块搬，比逐像素快得多 */
void gfx_scroll(int n) {
    if (!gfx_ok) return;
    int sh = n * gfx_scale;                          /* 真实像素行数 */
    int rows = gfx_h * gfx_scale - sh;               /* 要搬的行数 */
    int w = gfx_w * gfx_scale;
    for (int y = 0; y < rows; y++) {
        u32 *dst = fb + (long)y * pitch_px;
        u32 *src = fb + (long)(y + sh) * pitch_px;
        for (int x = 0; x < w; x++) dst[x] = src[x];
    }
    u32 c = gfx_pal[0];
    for (int y = rows; y < gfx_h * gfx_scale; y++) {
        u32 *line = fb + (long)y * pitch_px;
        for (int x = 0; x < w; x++) line[x] = c;
    }
}

/* 矩形背景存取（拖窗/鼠标光标用）：按真实像素原样搬，
 * 存的时候是什么花色，还回去还是什么花色 */
/* v1.59 修复：加屏幕边界裁剪。光标贴到屏幕底边时 16x16 逻辑
 * (设备 32x32) 会探出帧缓冲，原来直接越界读写，页崩伺候。 */
void gfx_save_rect(int x, int y, int w, int h, u32 *out) {
    if (!gfx_ok) return;
    int fbw = gfx_w * gfx_scale, fbh = gfx_h * gfx_scale;
    for (int r = 0; r < h * gfx_scale; r++) {
        int dy = y * gfx_scale + r;
        if (dy < 0 || dy >= fbh) continue;
        u32 *src = fb + (long)dy * pitch_px + x * gfx_scale;
        u32 *dst = out + (long)r * w * gfx_scale;
        for (int c = 0; c < w * gfx_scale; c++) {
            int dx = x * gfx_scale + c;
            if (dx < 0 || dx >= fbw) continue;
            dst[c] = src[c];
        }
    }
}

void gfx_restore_rect(int x, int y, int w, int h, const u32 *in) {
    if (!gfx_ok) return;
    int fbw = gfx_w * gfx_scale, fbh = gfx_h * gfx_scale;
    for (int r = 0; r < h * gfx_scale; r++) {
        int dy = y * gfx_scale + r;
        if (dy < 0 || dy >= fbh) continue;
        u32 *dst = fb + (long)dy * pitch_px + x * gfx_scale;
        const u32 *src = in + (long)r * w * gfx_scale;
        for (int c = 0; c < w * gfx_scale; c++) {
            int dx = x * gfx_scale + c;
            if (dx < 0 || dx >= fbw) continue;
            dst[c] = src[c];
        }
    }
}

/* v1.53：投屏用——读一个逻辑像素的真实颜色（0xRRGGBB）。
 * putpixel 只出不进，投屏得把屏幕读出来发走，补一个读入口 */
u32 gfx_readpixel(int x, int y) {
    if (!gfx_ok) return 0;
    if ((unsigned)x >= (unsigned)gfx_w || (unsigned)y >= (unsigned)gfx_h) return 0;
    return fb[(long)(y * gfx_scale) * pitch_px + x * gfx_scale] & 0xFFFFFF;
}

/* 开机初始化：读 stage2 留的模式信息，映射帧缓冲，点亮调色板 */

/* ---- 把显示切到 1080P（1920x1080x32） ----
 * QEMU 的 VBE BIOS 模式表里没有 1080P，但它模拟的 Bochs 显卡
 * 留了「万能旋钮」：直接写显卡寄存器（0x1CE/0x1CF）就能要
 * 任意分辨率，帧缓冲地址不变。stage2 的 VBE 只是先点亮个
 * 过渡画面 + 把帧缓冲地址留给我们。 */
#define DISPI_IDX 0x1CE
#define DISPI_VAL 0x1CF
#define XRES_1080P 1920
#define YRES_1080P 1080

static void dispi_set(u16 idx, u16 val) {
    outw(DISPI_IDX, idx);
    outw(DISPI_VAL, val);
}

/* 拧旋钮切 1080P，读回来验证，1 = 成功 */
static int dispi_1080p(void) {
    dispi_set(0, 0xB0C5);          /* 先报暗号：认识 Bochs 显卡 */
    dispi_set(1, XRES_1080P);      /* XRES：宽 */
    dispi_set(2, YRES_1080P);      /* YRES：高 */
    dispi_set(3, 32);              /* BPP：每像素 32 位 */
    dispi_set(6, XRES_1080P);      /* 虚拟宽（=实际宽） */
    dispi_set(7, YRES_1080P);      /* 虚拟高 */
    dispi_set(4, 0x41);            /* ENABLE | 线性帧缓冲 */
    outw(DISPI_IDX, 1);            /* 选中 XRES 寄存器，读回验证 */
    return inw(DISPI_VAL) == XRES_1080P;
}

/* v1.33：POST 用——写一个像素再读回来，验证帧缓冲真的可写 */
int gfx_fb_test(void) {
    if (!fb) return 0;
    u32 *p = fb + (long)(YRES_1080P - 1) * pitch_px + (XRES_1080P - 1);
    u32 old = *p;
    *p = 0x1A2B3C4Du;
    u32 r = *p;
    *p = old;                                /* 原样还回去 */
    return r == 0x1A2B3C4Du;
}

/* v1.76：帧缓冲物理地址（/dev/fb0 的 mmap 用）。
 * stage2 存在 0x5800 的 VBE stash 里，gfx_init 已映射进内核。 */
u32 gfx_fb_phys(void) {
    struct vbe_stash *v = (struct vbe_stash *)0x5800UL;
    if (!gfx_ok || v->fb_phys == 0) return 0;
    return v->fb_phys;
}

void gfx_init(void) {
    struct vbe_stash *v = (struct vbe_stash *)0x5800UL;
    if (v->fb_phys == 0) return;             /* stage2 没拿到 VBE */
    if (!dispi_1080p()) return;              /* 旋钮不认，保持过渡画面 */

    fb = (u32 *)(u64)v->fb_phys;
    pitch_px = XRES_1080P;                   /* 32bpp：一行 = 宽个像素 */
    gfx_w = XRES_1080P / gfx_scale;          /* 逻辑 960x540 */
    gfx_h = YRES_1080P / gfx_scale;
    gfx_ok = 1;

    /* 帧缓冲 8.1MB，跨几个 2MB 就补几页映射 */
    u64 base = v->fb_phys & ~0x1FFFFFULL;
    u64 end  = (u64)v->fb_phys + (u64)pitch_px * 4 * YRES_1080P;
    for (u64 a = base; a < end; a += 0x200000)
        vm_map_device(a);

    /* 0~15：照抄 VGA 标准 16 色，老代码的色号观感不变 */
    static const u32 vga16[16] = {
        0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA,
        0xAA5500, 0xAAAAAA, 0x555555, 0x5555FF, 0x55FF55, 0x55FFFF,
        0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF
    };
    for (int i = 0; i < 16; i++) gfx_pal[i] = vga16[i];
    /* 16~31：VGA 灰度阶梯（art 动画用 0~7，够用） */
    for (int i = 0; i < 16; i++) {
        u32 g = i * 0x11;
        gfx_pal[16 + i] = g | (g << 8) | (g << 16);
    }
    /* 32~79：壁纸渐变（深蓝→青），公式照抄老 set_palette，
       只是不再 >>2 压成 6 位——直接用 8 位真彩 */
    for (int i = 0; i < 48; i++) {
        int t = i * 100 / 47;
        u32 r = 10 + (30 * t) / 100;
        u32 g = 16 + (124 * t) / 100;
        u32 b = 48 + (82 * t) / 100;
        gfx_pal[32 + i] = (r << 16) | (g << 8) | b;
    }
    gfx_pal[80] = (18 << 16) | (18 << 8) | 26;   /* 工具条底 */
    gfx_pal[81] = (46 << 16) | (46 << 8) | 58;   /* 工具条按钮 */
    /* 100~224：5x5x5 色立方（v1.59 壁纸用）——主机端转换工具按同一
     * 公式量化，色号 = 100 + r*25 + g*5 + b，每档 {0,64,128,191,255} */
    static const u8 lv[5] = { 0, 64, 128, 191, 255 };
    for (int r = 0; r < 5; r++)
        for (int g = 0; g < 5; g++)
            for (int b = 0; b < 5; b++)
                gfx_pal[100 + r * 25 + g * 5 + b] =
                    ((u32)lv[r] << 16) | ((u32)lv[g] << 8) | (u32)lv[b];
}

/* ============================================================
 * v1.74：fbdev——用户态图形入口（XHG 500 号系统调用的后端）
 * 用户程序不直接摸显存（KPTI + 用户区恒等映射都容不下 8MB
 * 显存地址），改走「内核代拷」：程序在自己的内存里把一帧
 * 画好，一个 blit 系统调用整块搬上屏。设备分辨率 1920x1080
 * 32 位色，pitch = 7680 字节。
 * ============================================================ */

/* 设备分辨率与行距（真实像素，不是逻辑像素） */
void gfx_dev_info(u32 *w, u32 *h, u32 *pitch_bytes) {
    if (w) *w = gfx_ok ? (u32)(gfx_w * gfx_scale) : 0;
    if (h) *h = gfx_ok ? (u32)(gfx_h * gfx_scale) : 0;
    if (pitch_bytes) *pitch_bytes = gfx_ok ? (u32)pitch_px * 4 : 0;
}

/* 用户帧整块上屏：src 每行 w 个像素（紧凑排列），拷到 (x,y)。
 * 越界部分裁掉，返回 0 = 有点上屏，-1 = 没画。 */
int gfx_blit(int x, int y, int w, int h, const u32 *src) {
    if (!gfx_ok || !src || w <= 0 || h <= 0) return -1;
    int fbw = gfx_w * gfx_scale, fbh = gfx_h * gfx_scale;
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > fbw ? fbw : x + w;
    int y1 = y + h > fbh ? fbh : y + h;
    if (x0 >= x1 || y0 >= y1) return -1;
    for (int r = y0; r < y1; r++) {
        const u32 *s = src + (long)(r - y) * w + (x0 - x);
        u32 *d = fb + (long)r * pitch_px + x0;
        for (int c = x0; c < x1; c++) *d++ = *s++;
    }
    return 0;
}
