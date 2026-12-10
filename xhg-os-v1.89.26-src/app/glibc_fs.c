/* glibc_fs.c — v1.25 文件操作验收演示（linux10 命令加载）
 * 在 MiniOS 的 Linux 兼容层上跑标准 glibc 目录/文件 API：
 *   mkdir / open+write / rename / stat / unlink / rmdir / opendir+readdir
 * 每步打印结果，全过 = 兼容层目录操作补齐验收通过。
 */
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>

static int fails = 0;
#define CHECK(desc, ok) do { \
    printf("[%s] %s\n", (ok) ? "OK" : "FAIL", desc); \
    if (!(ok)) fails++; \
} while (0)

int main(void) {
    struct stat st;

    /* 1. mkdir 建目录 */
    int r = mkdir("/d1", 0755);
    CHECK("mkdir /d1", r == 0);
    r = mkdir("/d1", 0755);
    CHECK("mkdir /d1 again -> EEXIST", r != 0);

    /* 2. 建文件写内容 */
    int fd = open("/d1/hello.txt", O_CREAT | O_WRONLY, 0644);
    CHECK("open /d1/hello.txt (create)", fd >= 0);
    if (fd >= 0) {
        ssize_t n = write(fd, "hello from glibc_fs\n", 20);
        CHECK("write 20 bytes", n == 20);
        close(fd);
    }

    /* 3. stat 验目录和文件（区分 S_IFDIR / S_IFREG） */
    r = stat("/d1", &st);
    CHECK("stat /d1 is dir", r == 0 && S_ISDIR(st.st_mode));
    r = stat("/d1/hello.txt", &st);
    CHECK("stat /d1/hello.txt is file, size=20",
          r == 0 && S_ISREG(st.st_mode) && st.st_size == 20);

    /* 4. rename 文件 */
    r = rename("/d1/hello.txt", "/d1/hi.txt");
    CHECK("rename hello.txt -> hi.txt", r == 0);
    r = stat("/d1/hi.txt", &st);
    CHECK("stat /d1/hi.txt after rename", r == 0 && st.st_size == 20);

    /* 5. rename 目录 */
    r = rename("/d1", "/d2");
    CHECK("rename /d1 -> /d2", r == 0);
    r = stat("/d2/hi.txt", &st);
    CHECK("stat /d2/hi.txt (moved with dir)", r == 0 && st.st_size == 20);

    /* 6. opendir/readdir 列根目录（应能看到 d2） */
    DIR *d = opendir("/");
    int found = 0, entries = 0;
    if (d) {
        struct dirent *e;
        printf("readdir / :");
        while ((e = readdir(d)) != 0) {
            printf(" %s", e->d_name);
            entries++;
            if (strcmp(e->d_name, "d2") == 0) found = 1;
        }
        printf("\n");
        closedir(d);
    }
    CHECK("readdir / sees d2 (and . ..)", found && entries >= 3);

    /* 7. unlink 删文件、rmdir 删目录 */
    r = unlink("/d2/hi.txt");
    CHECK("unlink /d2/hi.txt", r == 0);
    r = rmdir("/d2");
    CHECK("rmdir /d2", r == 0);
    r = stat("/d2/hi.txt", &st);
    CHECK("stat deleted file -> ENOENT", r != 0);

    printf(fails ? "glibc_fs: %d FAIL\n" : "glibc_fs: all passed\n",
           fails ? fails : 0);
    return fails ? 1 : 0;
}
