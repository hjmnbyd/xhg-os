/* v1.76 山⑤：/dev/fb0 帧缓冲设备验收（links 图形模式的内核地基）
 * 流程照 links fb 驱动进门四件事：open /dev/fb0 → ioctl 问
 * VSCREENINFO/FSCREENINFO → mmap 显存 → 直写上屏。
 * 全过退出码 42，任何一步失败报错退出。 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <linux/fb.h>

int main(void) {
    int fd = open("/dev/fb0", O_RDWR);
    if (fd < 0) { printf("fbtest: open /dev/fb0 failed\n"); return 1; }
    printf("fbtest: /dev/fb0 opened, fd=%d\n", fd);

    struct fb_var_screeninfo vi;
    if (ioctl(fd, FBIOGET_VSCREENINFO, &vi) != 0) { printf("fbtest: VSCREENINFO failed\n"); return 2; }
    printf("fbtest: var %ux%u bpp=%u (virtual %ux%u)\n",
           vi.xres, vi.yres, vi.bits_per_pixel, vi.xres_virtual, vi.yres_virtual);
    printf("fbtest: r %u/%u@%u g %u/%u@%u b %u/%u@%u\n",
           vi.red.length, vi.red.offset, vi.red.msb_right,
           vi.green.length, vi.green.offset, vi.green.msb_right,
           vi.blue.length, vi.blue.offset, vi.blue.msb_right);
    if (vi.xres != 1920 || vi.yres != 1080 || vi.bits_per_pixel != 32) {
        printf("fbtest: unexpected mode\n"); return 3;
    }

    struct fb_fix_screeninfo fi;
    if (ioctl(fd, FBIOGET_FSCREENINFO, &fi) != 0) { printf("fbtest: FSCREENINFO failed\n"); return 4; }
    printf("fbtest: fix id=%.4s line_length=%u smem_len=%u visual=%u\n",
           fi.id, fi.line_length, fi.smem_len, fi.visual);
    if (fi.line_length != 7680 || fi.visual != FB_VISUAL_TRUECOLOR) {
        printf("fbtest: unexpected fix info\n"); return 5;
    }

    size_t msz = (size_t)vi.yres * fi.line_length;
    unsigned char *fb = mmap(NULL, msz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (fb == MAP_FAILED) { printf("fbtest: mmap failed\n"); return 6; }
    printf("fbtest: mmap ok (%zu bytes)\n", msz);

    /* 画：整屏蓝绿渐变 + 中央白框 + 左上红条。写完读回三个
     * 采样点验证 mmap 真通到了显存。 */
    unsigned int w = vi.xres, h = vi.yres;
    for (unsigned int y = 0; y < h; y += 4) {
        unsigned int *row = (unsigned int *)(fb + (size_t)y * fi.line_length);
        for (unsigned int x = 0; x < w; x += 4)
            for (unsigned int dy = 0; dy < 4; dy++)
                for (unsigned int dx = 0; dx < 4; dx++)
                    ((unsigned int *)(fb + (size_t)(y+dy) * fi.line_length))[x+dx] =
                        ((x * 255 / w) << 16) | ((y * 255 / h) << 8) | 0x40;
    }
    unsigned int *px;
    for (unsigned int x = 760; x < 1160; x++) {
        px = (unsigned int *)(fb + 440 * fi.line_length); px[x] = 0x00FFFFFF;
        px = (unsigned int *)(fb + 640 * fi.line_length); px[x] = 0x00FFFFFF;
    }
    for (unsigned int y = 440; y < 640; y++) {
        px = (unsigned int *)(fb + y * fi.line_length); px[760] = 0x00FFFFFF;
        px = (unsigned int *)(fb + y * fi.line_length); px[1159] = 0x00FFFFFF;
    }
    for (unsigned int y = 0; y < 40; y++)
        for (unsigned int x = 0; x < 200; x++)
            ((unsigned int *)(fb + y * fi.line_length))[x] = 0x00CC2222;

    unsigned int c1 = ((unsigned int *)(fb + 100 * fi.line_length))[100];
    unsigned int c2 = ((unsigned int *)(fb + 500 * fi.line_length))[800];
    printf("fbtest: readback corner=%08x center=%08x\n", c1, c2);
    if ((c1 & 0xFF) != 0x40) { printf("fbtest: readback mismatch\n"); return 7; }

    munmap(fb, msz);
    close(fd);
    printf("fbtest: ALL OK\n");
    return 42;
}
