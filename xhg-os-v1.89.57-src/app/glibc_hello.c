#include <stdio.h>

/* v1.13：glibc 静态 C 程序——兼容层第二级的验收对象。
 * 先在沙箱 Linux 上直接跑过，再装进 MiniOS 用 linux2 命令跑。
 * printf 背后是整套 glibc：TLS、brk 堆、stdio 缓冲、fstat 探测…… */
int main(void) {
    printf("Hello from real glibc, running on MiniOS!\n");
    printf("printf works: %d + %d = %d\n", 20, 25, 20 + 25);
    return 0;
}
