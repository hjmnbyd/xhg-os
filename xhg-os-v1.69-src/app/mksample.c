/* mksample.c — v1.34 回归辅助：造一个 MFS 文件给 xhgsum 算指纹 */
#include <stdio.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>

int main(void) {
    mkdir("/d1", 0755);                  /* 已存在就算了 */
    int fd = open("/d1/xhg.txt", O_CREAT | O_WRONLY | O_TRUNC, 0644);
    if (fd < 0) { printf("mksample: open failed\n"); return 1; }
    ssize_t n = write(fd, "MiniOS v1.34 XHG sample file\n", 29);
    close(fd);
    if (n != 29) { printf("mksample: write short\n"); return 2; }
    printf("mksample: /d1/xhg.txt created (29 B)\n");
    return 0;
}
