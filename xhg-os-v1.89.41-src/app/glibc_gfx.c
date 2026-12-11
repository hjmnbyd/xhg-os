/* v1.74：fbdev 图形验收——XHG 502 号系统调用
 * op0 查询（分辨率/行距）→ malloc 8.3MB 双缓冲（走 mmap 大块路径）
 * → 用户态画渐变 + 彩条 + 圆环 → op1 整块 blit 上屏 → 睡 4 秒
 * （给截图留窗口）→ exit 21。
 * 编译：gcc -static -O2 glibc_gfx.c -o glibc_gfx（静态 glibc） */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/syscall.h>

struct fbinfo { unsigned magic, bpp, w, h, pitch; };

#define XGFB_MAGIC 0x58474642u

static unsigned px(unsigned r, unsigned g, unsigned b) {
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

int main(void) {
    struct fbinfo fi;
    long r = syscall(502, 0, &fi);
    if (r != 0 || fi.magic != XGFB_MAGIC) {
        printf("gfx: query fail ret=%ld magic=%x\n", r, fi.magic);
        return 1;
    }
    printf("gfx: fbdev %ux%u bpp%u pitch%u\n", fi.w, fi.h, fi.bpp, fi.pitch);

    int W = (int)fi.w, H = (int)fi.h;
    size_t fsize = (size_t)fi.w * fi.h * 4;
    unsigned *buf = malloc(fsize);           /* 8.3MB：glibc 走 mmap 大块 */
    if (!buf) { printf("gfx: malloc %zu fail\n", fsize); return 2; }
    memset(buf, 0, fsize);

    /* 上半：RGB 渐变场 */
    for (int y = 0; y < H / 2; y++)
        for (int x = 0; x < W; x++)
            buf[(long)y * W + x] = px(x * 255 / W, y * 510 / H, (x + y) * 255 / (W + H / 2));

    /* 下半：8 条标准彩条（SMPTE 风格） */
    static const unsigned bars[8][3] = {
        {255,255,255},{255,255,0},{0,255,255},{0,255,0},
        {255,0,255},{255,0,0},{0,0,255},{0,0,0}
    };
    for (int y = H / 2; y < H; y++)
        for (int x = 0; x < W; x++) {
            int bi = x * 8 / W;
            buf[(long)y * W + x] = px(bars[bi][0], bars[bi][1], bars[bi][2]);
        }

    /* 右下角同心圆环（抗锯齿没有，纯色环） */
    int cx = W * 3 / 4, cy = H * 3 / 4;
    for (int y = cy - 120; y < cy + 120; y++)
        for (int x = cx - 120; x < cx + 120; x++) {
            if (x < 0 || x >= W || y < 0 || y >= H) continue;
            int d = (x - cx) * (x - cx) + (y - cy) * (y - cy);
            if (d < 120 * 120 && (d / 144) % 2 == 0)
                buf[(long)y * W + x] = px(255, 64, 192);
        }

    r = syscall(502, 1, 0, 0, W, H, buf);    /* blit：a6=buf 走 r9 */
    printf("gfx: blit ret=%ld, sleeping 4s\n", r);
    fflush(stdout);

    struct timespec ts = { 4, 0 };
    nanosleep(&ts, 0);

    /* 第二帧：验证连续 blit（纯蓝场） */
    for (long i = 0; i < (long)W * H; i++) buf[i] = px(16, 32, 128);
    r = syscall(502, 1, 0, 0, W, H, buf);
    printf("gfx: second blit ret=%ld\n", r);
    fflush(stdout);
    ts.tv_sec = 3;
    nanosleep(&ts, 0);

    free(buf);
    return 21;
}
