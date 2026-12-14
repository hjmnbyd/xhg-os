/* ============================================================
 * wgx.h —— XHG OS 用户态 widget 层（v1.75 山④）
 * 直连 fbdev（502 号系统调用）：表面 / 窗口 / 2D 图元 / ASCII 文字
 * / 键盘鼠标事件，单头文件即插即用。
 * 依赖：静态或动态 glibc 均可（只用 syscall + malloc + string）。
 * ============================================================ */
#ifndef WGX_H
#define WGX_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/syscall.h>
#include "wgx_font.h"

/* ---- 502 号：op0 查询 / op1 blit / op2 读键 / op3 鼠标 ---- */
#define WGX_FB_MAGIC 0x58474642u

struct wgx_fbinfo {
    uint32_t magic, bpp, w, h, pitch;
};

struct wgx_mouse {
    int16_t dx, dy;
    uint8_t btn, pad;
};

static inline long wgx_query(struct wgx_fbinfo *fi) {
    return syscall(502, 0L, fi);
}
static inline long wgx_blit(int x, int y, int w, int h, const void *buf) {
    return syscall(502, 1L, (long)x, (long)y, (long)w, h, buf);
}
static inline int wgx_getkey(void) {
    long r = syscall(502, 2L);
    return (int)r;
}
static inline long wgx_mousepoll(struct wgx_mouse *m) {
    return syscall(502, 3L, m);
}

/* ---- 颜色（0xRRGGBB） ---- */
#define WGX_RGB(r, g, b) (0xFF000000u | ((r) << 16) | ((g) << 8) | (b))

/* ---- 表面：整屏用户帧，画好一帧整块上屏 ---- */
typedef struct {
    uint32_t *px;
    int w, h;
} wgx_surface;

static int wgx_init(wgx_surface *s) {
    struct wgx_fbinfo fi;
    if (wgx_query(&fi) != 0 || fi.magic != WGX_FB_MAGIC) return -1;
    s->w = (int)fi.w;
    s->h = (int)fi.h;
    s->px = malloc((size_t)s->w * s->h * 4);
    if (!s->px) return -2;
    memset(s->px, 0, (size_t)s->w * s->h * 4);
    return 0;
}
static inline void wgx_present(const wgx_surface *s) {
    wgx_blit(0, 0, s->w, s->h, s->px);
}

/* ---- 2D 图元（无裁剪复杂度，越界点安全丢弃） ---- */
static inline void wgx_pixel(wgx_surface *s, int x, int y, uint32_t c) {
    if (x < 0 || y < 0 || x >= s->w || y >= s->h) return;
    s->px[(long)y * s->w + x] = c;
}
static void wgx_fill(wgx_surface *s, int x0, int y0, int x1, int y1, uint32_t c) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= s->w) x1 = s->w - 1;
    if (y1 >= s->h) y1 = s->h - 1;
    for (int y = y0; y <= y1; y++) {
        uint32_t *row = s->px + (long)y * s->w;
        for (int x = x0; x <= x1; x++) row[x] = c;
    }
}
static void wgx_rect(wgx_surface *s, int x0, int y0, int x1, int y1, uint32_t c) {
    wgx_fill(s, x0, y0, x1, y0, c);
    wgx_fill(s, x0, y1, x1, y1, c);
    wgx_fill(s, x0, y0, x0, y1, c);
    wgx_fill(s, x1, y0, x1, y1, c);
}
static void wgx_line(wgx_surface *s, int x0, int y0, int x1, int y1, uint32_t c) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int sx = x1 > x0 ? 1 : -1, sy = y1 > y0 ? 1 : -1;
    int err = dx - dy;
    for (;;) {
        wgx_pixel(s, x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = err * 2;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx)  { err += dx; y0 += sy; }
    }
}
static void wgx_circle(wgx_surface *s, int cx, int cy, int r, uint32_t c) {
    for (int y = -r; y <= r; y++)
        for (int x = -r; x <= r; x++) {
            int d = x * x + y * y;
            if (d <= r * r && d > (r - 2) * (r - 2))  /* 描边圆环 */
                wgx_pixel(s, cx + x, cy + y, c);
        }
}

/* ---- 文字：ASCII 8x8，scale 倍放大 ---- */
static void wgx_char(wgx_surface *s, int x, int y, char ch, uint32_t fg, int scale) {
    if (ch < 0x20 || ch > 0x7E) ch = '?';
    const unsigned char *g = wgx_font[ch - 0x20];
    for (int r = 0; r < 8; r++)
        for (int c = 0; c < 8; c++) {
            if (!(g[r] & (0x80u >> c))) continue;
            if (scale == 1)
                wgx_pixel(s, x + c, y + r, fg);
            else
                wgx_fill(s, x + c * scale, y + r * scale,
                         x + c * scale + scale - 1, y + r * scale + scale - 1, fg);
        }
}
static void wgx_text(wgx_surface *s, int x, int y, const char *str,
                     uint32_t fg, int scale) {
    while (*str) {
        wgx_char(s, x, y, *str++, fg, scale);
        x += 8 * scale;
    }
}
static void wgx_text_bg(wgx_surface *s, int x, int y, const char *str,
                        uint32_t fg, uint32_t bg, int scale) {
    int w = 0;
    for (const char *p = str; *p; p++) w += 8 * scale;
    if (w) wgx_fill(s, x, y, x + w - 1, y + 8 * scale - 1, bg);
    wgx_text(s, x, y, str, fg, scale);
}

/* ---- 窗口：标题栏 + 边框 + 客户区 ---- */
typedef struct {
    int x, y, w, h;          /* 外框（含标题栏） */
    const char *title;
    uint32_t bg, border, title_bg, title_fg;
    int th;                  /* 标题栏高 */
} wgx_window;

static void wgx_window_draw(wgx_surface *s, const wgx_window *wn) {
    wgx_fill(s, wn->x, wn->y, wn->x + wn->w - 1, wn->y + wn->h - 1, wn->bg);
    wgx_rect(s, wn->x, wn->y, wn->x + wn->w - 1, wn->y + wn->h - 1, wn->border);
    wgx_fill(s, wn->x + 2, wn->y + 2, wn->x + wn->w - 3, wn->y + 2 + wn->th - 1,
             wn->title_bg);
    /* 左上角假关闭钮：红方块 */
    wgx_fill(s, wn->x + 6, wn->y + 5, wn->x + 11, wn->y + 10, WGX_RGB(220, 60, 60));
    if (wn->title)
        wgx_text(s, wn->x + 18, wn->y + 4, wn->title, wn->title_fg, 1);
}

#endif /* WGX_H */
