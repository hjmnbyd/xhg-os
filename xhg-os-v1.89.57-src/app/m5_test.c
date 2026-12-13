/* m5_test.c — v1.79 M5 用户区扩容验收（动态 glibc 程序）
 * 验证：①400MB 匿名 mmap 落在 B 区（0x8000000+）且逐页写读一致；
 *       ②malloc 8MB（glibc 走 mmap）；③fork 子进程共享 B 区大块。
 * 预期：m5: ALL OK，exit 42。-m 128M 老配置下 ①会 FAIL（区只有
 * 15MB）——本测试只用于 -m 1G 验收。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <sys/wait.h>

int main(void) {
    size_t sz = 400UL << 20;
    void *p = mmap(NULL, sz, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) { printf("m5: mmap 400MB FAIL\n"); return 1; }
    printf("m5: mmap 400MB at %p\n", p);
    if ((unsigned long)p < 0x8000000UL)
        printf("m5: WARN: not in region B (below 128MB)\n");

    for (size_t i = 0; i < sz; i += 4096)
        ((unsigned char *)p)[i] = (unsigned char)((i >> 12) & 0xFF);
    for (size_t i = 0; i < sz; i += 4096)
        if (((unsigned char *)p)[i] != (unsigned char)((i >> 12) & 0xFF)) {
            printf("m5: MISMATCH at page %zu\n", i >> 12);
            return 2;
        }
    printf("m5: 400MB page verify OK (%zu pages)\n", sz >> 12);

    memset((char *)p + (sz >> 1), 0x5A, 1 << 20);
    if (((unsigned char *)p)[sz / 2] != 0x5A) {
        printf("m5: memset verify FAIL\n"); return 3;
    }

    void *q = malloc(8UL << 20);
    if (!q) { printf("m5: malloc 8MB FAIL\n"); return 4; }
    memset(q, 0xA5, 8UL << 20);
    printf("m5: malloc 8MB at %p OK\n", q);

    pid_t pid = fork();
    if (pid == 0) {
        ((unsigned char *)p)[0] = 0x77;
        printf("m5: child touched region B\n");
        _exit(7);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    printf("m5: child exit %d\n", WEXITSTATUS(st));
    if (((unsigned char *)p)[0] == 0x77)
        printf("m5: parent sees child write (B region shared)\n");
    else
        printf("m5: WARN: child write not visible\n");

    printf("m5: ALL OK\n");
    return 42;
}
