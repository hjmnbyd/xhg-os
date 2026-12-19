/* glibc_ffx.c — v1.79 disk3 火狐文件仓验收（ffxtest 命令加载）
 * 标准glibc文件API打 /ffx/ 路径，内核 vfs 的 ffstore 分支接客：
 *   open → fstat(size) → read 首块 → pread 中/尾块 → ELF 魔数 → unlink 拒绝
 * 仓里打包了两个文件（ff_port/ff_pack.py）：
 *   test1m.bin            1MB 确定性图案：byte[i] = (i*7+13)&0xFF
 *   lib/libgtk-3.so.0     宿主 GTK3 真库（ELF，几 MB）
 * 全过 = disk3 副通道 + ffstore 表驱动读验收通过。
 */
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>

static int fails = 0;
#define CHECK(desc, ok) do { \
    printf("[%s] %s\n", (ok) ? "OK" : "FAIL", desc); \
    if (!(ok)) fails++; \
} while (0)

static unsigned char buf[4096];

static int pat_ok(const unsigned char *b, long off, int n) {
    for (int i = 0; i < n; i++)
        if (b[i] != (unsigned char)((off + i) * 7 + 13)) return 0;
    return 1;
}

int main(void) {
    struct stat st;

    /* 1. stat：表驱动拿大小 */
    int r = stat("/ffx/test1m.bin", &st);
    CHECK("stat /ffx/test1m.bin size=1048576", r == 0 && st.st_size == 1048576);

    /* 2. open + read 首块 */
    int fd = open("/ffx/test1m.bin", O_RDONLY);
    CHECK("open /ffx/test1m.bin", fd >= 0);
    if (fd >= 0) {
        ssize_t n = read(fd, buf, 512);
        CHECK("read first 512B", n == 512);
        CHECK("first 512B pattern", pat_ok(buf, 0, 512));

        /* 3. pread 中间与末尾（不动指针） */
        n = pread(fd, buf, 512, 1048576 / 2);
        CHECK("pread middle 512B", n == 512);
        CHECK("middle pattern", pat_ok(buf, 1048576 / 2, 512));
        n = pread(fd, buf, 512, 1048576 - 512);
        CHECK("pread last 512B", n == 512);
        CHECK("last pattern", pat_ok(buf, 1048576 - 512, 512));

        /* 4. 顺序读整文件校验（1MB 全扫，验连续扇区段不串位） */
        lseek(fd, 0, SEEK_SET);
        long off = 0;
        int bad = 0;
        for (;;) {
            n = read(fd, buf, sizeof(buf));
            if (n <= 0) break;
            if (!pat_ok(buf, off, (int)n)) { bad = 1; break; }
            off += n;
        }
        CHECK("full 1MB sequential verify", off == 1048576 && !bad);
        close(fd);
    }

    /* 5. GTK 真库：ELF 魔数 + 大小对得上表 */
    r = stat("/ffx/lib/libgtk-3.so.0", &st);
    CHECK("stat /ffx/lib/libgtk-3.so.0", r == 0 && st.st_size > 1000000);
    fd = open("/ffx/lib/libgtk-3.so.0", O_RDONLY);
    CHECK("open libgtk-3.so.0", fd >= 0);
    if (fd >= 0) {
        ssize_t n = read(fd, buf, 4);
        CHECK("libgtk ELF magic", n == 4 && buf[0] == 0x7F &&
              buf[1] == 'E' && buf[2] == 'L' && buf[3] == 'F');
        close(fd);
    }

    /* 6. 只读语义：unlink 必须被拒 */
    r = unlink("/ffx/test1m.bin");
    CHECK("unlink /ffx/ -> EPERM", r != 0 && errno == EPERM);

    printf(fails ? "ffxtest: %d FAIL\n" : "ffxtest: ALL DONE\n", fails);
    return fails ? 42 : 0;
}
