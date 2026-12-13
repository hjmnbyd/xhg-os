#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/utsname.h>
#include <unistd.h>

/* v1.17：兼容层第三级的验收对象。
 * 先在沙箱 Linux 上直接跑过，再装进 MiniOS 用 linux3 命令跑。
 * 这一版用上真 mmap（大块内存）、read(0) 键盘输入、
 * uname/getpid/clock_gettime——每一样背后都是新接的系统调用。 */
int main(void) {
    struct utsname un;
    if (uname(&un) == 0)
        printf("[%s %s]\n", un.sysname, un.release);
    printf("Hello from real glibc, interactive edition!\n");
    printf("pid = %ld\n", (long)getpid());

    /* 小内存：走 brk 堆 */
    int *a = malloc(100 * sizeof(int));
    if (!a) { printf("malloc(100 ints) failed\n"); return 1; }
    for (int i = 0; i < 100; i++) a[i] = i * i;
    long sum = 0;
    for (int i = 0; i < 100; i++) sum += a[i];
    printf("brk heap: sum of squares 0..99 = %ld\n", sum);
    free(a);

    /* 大内存（1MB）：glibc 会走 mmap，以前这步直接失败 */
    char *big = malloc(1 << 20);
    if (!big) { printf("malloc(1MB) failed (mmap missing?)\n"); return 1; }
    memset(big, 0x5A, 1 << 20);
    long ones = 0;
    for (long i = 0; i < (1 << 20); i += 4096) ones += big[i] == 0x5A;
    printf("mmap 1MB: %ld pages filled OK\n", ones);

    /* 时钟：开机以来的时间 */
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    printf("uptime: %ld.%02ld s\n", ts.tv_sec, ts.tv_nsec / 10000000);

    /* 交互：read(0) 真正从键盘读 */
    char name[64];
    printf("What's your name? ");
    fflush(stdout);
    if (!fgets(name, sizeof name, stdin)) { printf("\n"); return 0; }
    name[strcspn(name, "\n")] = 0;
    if (!name[0]) name[0] = '?', name[1] = 0;
    printf("Nice to meet you, %s! Your glibc program just ran on MiniOS.\n", name);
    return 0;
}
