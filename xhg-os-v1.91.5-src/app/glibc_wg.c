/* ============================================================
 * glibc_wg.c —— v1.75 山④ widget 地基验收（wgx.h 首个用户）
 * 场景：深色桌面 + 两个真窗口（标题栏/边框/关闭钮）+ 8x8 文字
 * 事件循环：键盘打字进窗口 1（退格/回车可用），窗口 2 实时显示
 * 键值与鼠标位移；鼠标十字光标全屏移动；ESC 退出 code 42。
 * 编译：gcc -static -O2 glibc_wg.c -o glibc_wg（静态 glibc）
 * ============================================================ */
#include <stdio.h>
#include <string.h>
#include "wgx.h"

#define ESC 27
#define BS  8
#define LF  10

int main(void) {
    wgx_surface s;
    if (wgx_init(&s) != 0) {
        printf("wg: fbdev init fail\n");
        return 1;
    }
    printf("wg: surface %dx%d ready\n", s.w, s.h);

    /* 窗口 1：打字机 */
    wgx_window w1 = {
        .x = s.w / 8, .y = s.h / 8, .w = s.w * 3 / 8, .h = s.h * 3 / 8,
        .title = "XHG WGX demo - type here",
        .bg = WGX_RGB(24, 28, 36), .border = WGX_RGB(90, 160, 255),
        .title_bg = WGX_RGB(30, 60, 120), .title_fg = WGX_RGB(235, 240, 250),
        .th = 16,
    };
    /* 窗口 2：事件监视器 */
    wgx_window w2 = {
        .x = s.w * 11 / 16, .y = s.h / 8, .w = s.w / 4, .h = s.h / 3,
        .title = "events",
        .bg = WGX_RGB(20, 32, 26), .border = WGX_RGB(90, 220, 140),
        .title_bg = WGX_RGB(24, 80, 48), .title_fg = WGX_RGB(235, 250, 240),
        .th = 16,
    };

    char line[64] = "hello widget!";
    int len = (int)strlen(line);
    int mx = s.w / 2, my = s.h / 2;      /* 鼠标累计位置 */
    int lastkey = -1, frames = 0, drawn = 0;
    int blink = 0;

    for (;;) {
        int dirty = 0;

        /* ---- 输入：能收多少收多少 ---- */
        int k;
        while ((k = wgx_getkey()) != -1) {
            lastkey = k;
            dirty = 1;
            if (k == ESC) {
                printf("wg: esc, %d frames, %d presents\n", frames, drawn);
                return 42;
            }
            if (k == '\n' || k == '\r') len = 0;
            else if (k == BS) { if (len > 0) len--; }
            else if (k >= 32 && k < 127 && len < 60) line[len++] = (char)k;
            line[len] = 0;
        }
        struct wgx_mouse m;
        if (wgx_mousepoll(&m) == 0 && (m.dx || m.dy || m.btn)) {
            mx += m.dx; my += m.dy;
            if (mx < 0) mx = 0;
            if (my < 0) my = 0;
            if (mx >= s.w) mx = s.w - 1;
            if (my >= s.h) my = s.h - 1;
            dirty = 1;
        }

        /* ---- 渲染（有脏或光标闪烁节拍才上屏） ---- */
        frames++;
        if (!dirty && frames % 512 != 0) continue;
        blink = !blink;

        /* 桌面：竖直深蓝渐变 */
        for (int y = 0; y < s.h; y++) {
            uint32_t c = WGX_RGB(10 + y * 30 / s.h, 14 + y * 40 / s.h,
                                 26 + y * 70 / s.h);
            for (int x = 0; x < s.w; x++) s.px[(long)y * s.w + x] = c;
        }
        wgx_text(&s, s.w / 2 - 60, 8, "XHG OS - WGX widget foundation",
                 WGX_RGB(160, 190, 230), 1);

        wgx_window_draw(&s, &w1);
        wgx_text(&s, w1.x + 10, w1.y + w1.th + 10, line, WGX_RGB(230, 240, 255), 2);
        if (blink)  /* 光标 */
            wgx_fill(&s, w1.x + 10 + len * 16, w1.y + w1.th + 10,
                     w1.x + 13 + len * 16, w1.y + w1.th + 25,
                     WGX_RGB(120, 200, 255));
        wgx_text(&s, w1.x + 10, w1.y + w1.h - 24,
                 "enter=clear  bksp=del  esc=quit", WGX_RGB(110, 130, 160), 1);

        wgx_window_draw(&s, &w2);
        char buf[48];
        snprintf(buf, sizeof buf, "key   : %d", lastkey);
        wgx_text(&s, w2.x + 10, w2.y + w2.th + 12, buf, WGX_RGB(200, 255, 220), 1);
        snprintf(buf, sizeof buf, "mouse : %d,%d", mx, my);
        wgx_text(&s, w2.x + 10, w2.y + w2.th + 26, buf, WGX_RGB(200, 255, 220), 1);
        snprintf(buf, sizeof buf, "btn   : %s", (m.btn & 1) ? "LEFT" : "-");
        wgx_text(&s, w2.x + 10, w2.y + w2.th + 40, buf, WGX_RGB(200, 255, 220), 1);
        snprintf(buf, sizeof buf, "frames: %d", frames);
        wgx_text(&s, w2.x + 10, w2.y + w2.th + 54, buf, WGX_RGB(200, 255, 220), 1);

        /* 鼠标十字光标（最上层） */
        wgx_line(&s, mx - 8, my, mx + 8, my, WGX_RGB(255, 230, 90));
        wgx_line(&s, mx, my - 8, mx, my + 8, WGX_RGB(255, 230, 90));
        wgx_pixel(&s, mx, my, WGX_RGB(255, 90, 90));

        wgx_present(&s);
        drawn++;
    }
}
