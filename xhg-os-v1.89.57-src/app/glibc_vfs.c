#include <stdio.h>
#include <string.h>

/* v1.19：fd/VFS 的验收对象。
 * 程序里只有普普通通的 fopen/fprintf/fgets/fclose——glibc 底下
 * 会走 openat/fstat/read/write/close 这串系统调用，翻译官把它们
 * 翻成 MiniOS 的 fd 表 + VFS + MFS 磁盘文件系统。
 * 先在沙箱 Linux 上直接跑过，再装进 MiniOS 用 linux5 命令跑。 */
int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);   /* 不缓冲：输出按真实顺序出现 */

    /* 1. 写：fopen("w") + fprintf（O_CREAT|O_TRUNC，从零写） */
    FILE *f = fopen("/note.txt", "w");
    if (!f) { printf("[vfs] fopen w failed!\n"); return 1; }
    fprintf(f, "hello from MiniOS v1.19\n");
    fprintf(f, "fd table + VFS + MFS, all mine\n");
    fclose(f);
    printf("[vfs] wrote /note.txt (fopen w + fprintf)\n");

    /* 2. 读：fopen("r") + fgets（glibc 内部会 fstat 看块大小） */
    f = fopen("/note.txt", "r");
    if (!f) { printf("[vfs] fopen r failed!\n"); return 1; }
    char line[128];
    printf("[vfs] read back:\n");
    while (fgets(line, sizeof(line), f))
        printf("  | %s", line);
    fclose(f);

    /* 3. 追加：fopen("a")（O_APPEND，指针自动到文件尾） */
    f = fopen("/note.txt", "a");
    if (!f) { printf("[vfs] fopen a failed!\n"); return 1; }
    fprintf(f, "appended line, third open\n");
    fclose(f);
    printf("[vfs] appended one line (fopen a)\n");

    printf("[vfs] all done. try 'mcat /note.txt' in shell!\n");
    return 0;
}
