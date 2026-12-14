/* ============================================================
 * v1.20 — 动态链接 glibc 演示程序
 * 与 linux2~linux5 的程序唯一区别：编译时不加 -static。
 * 这样 gcc 生成的是「动态 ELF」：文件里只有程序自己（约 16KB），
 * 调 printf/malloc 时跳的是 GOT 表里的空位，等 ld.so 把
 * libc.so.6 链接进来才填上真地址。
 * 在真 Linux 上跑它靠 /lib64/ld-linux-x86-64.so.2 当中间人；
 * 在 MiniOS 上，linux6 命令把 ld.so 也装进内存跳进去——
 * 中间人还是那个中间人，只是给它配了个迷你内核当后台。
 * ============================================================ */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(void) {
    printf("[dyn] hello from a dynamically-linked glibc program!\n");
    printf("[dyn] interpreter: /lib64/ld-linux-x86-64.so.2\n");

    char *p = malloc(128);
    if (!p) { printf("[dyn] malloc failed\n"); return 1; }
    snprintf(p, 128, "[dyn] malloc+snprintf ok, pid=%d", (int)getpid());
    printf("%s\n", p);
    free(p);

    printf("[dyn] dynamic linking works. bye!\n");
    return 0;
}
