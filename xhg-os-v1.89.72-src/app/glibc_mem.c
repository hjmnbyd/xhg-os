/* v1.74 山②：内存管理验收程序（静态 glibc）
 * 覆盖四块：
 *   [1] 匿名 mmap 1MB 读写回绕 pattern
 *   [2] 文件映射 mmap：建文件 → 整页映射对内容 → 非零页对齐偏移映射 → 经映射写
 *   [3] malloc 4MB 大块（glibc 走 mmap，失败落 brk）+ realloc 扩到 8MB（mremap 路径）
 *   [4] 本程序自身即约 800KB 静态 glibc ELF——能跑起来就是大程序流式装载的活证
 * 全过退出码 42，任何一项失败退出码 1。
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>

static unsigned char pat(unsigned long i) { return (unsigned char)(i * 7U + 3U); }

int main(void) {
    int fail = 0;

    /* ---- [1] 匿名 mmap 1MB ---- */
    {
        size_t N = 1UL << 20;
        unsigned char *p = mmap(NULL, N, PROT_READ | PROT_WRITE,
                                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) {
            printf("[1] anon mmap 1MB FAIL\n");
            return 1;
        }
        printf("[1] anon mmap 1MB @ %p\n", (void *)p);
        for (unsigned long i = 0; i < N; i++) p[i] = pat(i);
        for (unsigned long i = 0; i < N; i++)
            if (p[i] != pat(i)) {
                printf("[1] pattern FAIL @ %lu\n", i);
                fail = 1;
                break;
            }
        if (!fail) printf("[1] anon 1MB pattern ok\n");
        munmap(p, N);
    }
    if (fail) return 1;

    /* ---- [2] 文件映射 ---- */
    {
        const char *fn = "mem_t2.bin";
        enum { FSZ = 8192, OFF = 4096 };
        unsigned char wbuf[FSZ];
        for (int i = 0; i < FSZ; i++) wbuf[i] = (unsigned char)(i * 13U + 5U);

        int fd = open(fn, O_RDWR | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) { printf("[2] open FAIL\n"); return 1; }
        ssize_t wn = write(fd, wbuf, FSZ);
        if (wn != FSZ) { printf("[2] write FAIL (%zd)\n", wn); return 1; }

        /* 整文件映射，从头对内容 */
        unsigned char *m = mmap(NULL, FSZ, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
        if (m == MAP_FAILED) { printf("[2] mmap file FAIL\n"); return 1; }
        printf("[2] file mmap %d B @ %p\n", FSZ, (void *)m);
        if (memcmp(m, wbuf, FSZ) != 0) { printf("[2] content FAIL\n"); fail = 1; }

        /* 非零页对齐偏移 4096：读出来的应是文件 4096 号字节起。
         * （真 Linux/glibc：mmap 偏移必须页对齐，非对齐直接 EINVAL，
         *  2026-12-07 实测 glibc __mmap64 入口 test $0xfff,%r9d
         *  用户态就拦——原来的 512 偏移用例与真 Linux 相悖，改对齐。） */
        unsigned char *m2 = mmap(NULL, 4096, PROT_READ, MAP_PRIVATE, fd, OFF);
        if (m2 == MAP_FAILED) { printf("[2] mmap offset FAIL\n"); fail = 1; }
        else {
            if (memcmp(m2, wbuf + OFF, 4096) != 0) { printf("[2] offset content FAIL\n"); fail = 1; }
            else printf("[2] offset 4096 mapping ok\n");
            munmap(m2, 4096);
        }

        /* 经映射写（无页保护，写即内存）：改头 16 字节再对回去 */
        if (!fail) {
            memset(m, 0xAB, 16);
            if (m[0] != 0xAB || m[15] != 0xAB) { printf("[2] write-via-map FAIL\n"); fail = 1; }
            else printf("[2] write via mapping ok\n");
        }
        munmap(m, FSZ);
        close(fd);
        /* 删掉测试文件，别在镜像里留垃圾 */
        unlink(fn);
    }
    if (fail) return 1;

    /* ---- [3] malloc 大块 + realloc ---- */
    {
        size_t N1 = 4UL << 20, N2 = 8UL << 20;
        unsigned char *big = malloc(N1);
        if (!big) { printf("[3] malloc 4MB FAIL\n"); return 1; }
        printf("[3] malloc 4MB @ %p\n", (void *)big);
        for (unsigned long i = 0; i < N1; i++) big[i] = pat(i ^ 0x555555UL);
        for (unsigned long i = 0; i < N1; i++)
            if (big[i] != pat(i ^ 0x555555UL)) { printf("[3] 4MB verify FAIL\n"); fail = 1; break; }
        if (fail) return 1;
        printf("[3] 4MB pattern ok\n");

        unsigned char *grown = realloc(big, N2);   /* glibc 大块走 mremap */
        if (!grown) { printf("[3] realloc 8MB FAIL\n"); return 1; }
        printf("[3] realloc -> 8MB @ %p\n", (void *)grown);
        for (unsigned long i = 0; i < N1; i++)
            if (grown[i] != pat(i ^ 0x555555UL)) { printf("[3] realloc preserve FAIL @ %lu\n", i); fail = 1; break; }
        if (fail) return 1;
        /* 新增后半段也要能写能读 */
        for (unsigned long i = N1; i < N2; i++) grown[i] = pat(i);
        for (unsigned long i = N1; i < N2; i++)
            if (grown[i] != pat(i)) { printf("[3] upper half FAIL\n"); fail = 1; break; }
        if (!fail) printf("[3] realloc 8MB ok\n");
        free(grown);
    }
    if (fail) return 1;

    /* ---- [4] 大 ELF 装载活证 ---- */
    printf("[4] this program is a ~800KB static glibc ELF, streaming-loaded fine\n");

    printf(fail ? "MEM FAIL\n" : "ALL mem done\n");
    return fail ? 1 : 42;
}
