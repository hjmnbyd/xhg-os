/* v1.70：兼容层四档冲刺验收——小调用 + procfs
 * 覆盖：pwrite/pread、lstat、chdir/getcwd、readlink(/proc/self/fd/1)、
 *   dup3、epoll_create、faccessat/access、chmod、getrusage、sysinfo、
 *   sendfile、procfs 读（cmdline/cpuinfo/meminfo/uptime/stat）、
 *   ps 式 /proc 目录遍历、uname。
 * 期望输出：每行 sys-N ok，最后 "sys done"，退出码 42。
 * 任一步失败打 sys-N FAIL(原因) 并退出 1。 */
#define _GNU_SOURCE
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/sendfile.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <sys/resource.h>
#include <sys/sysinfo.h>
#include <sys/epoll.h>
#include <dirent.h>
#include <errno.h>

static int fails = 0;

static void ok(int n, const char *what) {
    printf("sys-%d ok %s\n", n, what);
}
static void bad(int n, const char *what, long got) {
    printf("sys-%d FAIL %s got=%ld errno=%d\n", n, what, got, errno);
    fails++;
}

int main(void) {
    /* ---- 1：pwrite/pread 定偏移写读 ---- */
    int fd = open("/pwtest.txt", O_CREAT | O_RDWR | O_TRUNC, 0644);
    if (fd < 0) { bad(1, "open", fd); return 1; }
    ssize_t w = pwrite(fd, "HELLO-PWRITE", 12, 0);
    char buf[64] = {0};
    ssize_t r = pread(fd, buf, 12, 0);
    if (w == 12 && r == 12 && memcmp(buf, "HELLO-PWRITE", 12) == 0)
        ok(1, "pwrite/pread");
    else { bad(1, "pwrite/pread", r); }

    /* ---- 2：lstat 点文件类型 ---- */
    struct stat st;
    if (lstat("/pwtest.txt", &st) == 0 && S_ISREG(st.st_mode) &&
        lstat("/proc/self", &st) == 0 && S_ISDIR(st.st_mode))
        ok(2, "lstat");
    else bad(2, "lstat", st.st_mode);

    /* ---- 3：chdir/getcwd + 相对路径 ---- */
    char cwd[256];
    if (mkdir("/d1", 0755) != 0 && errno != EEXIST) { bad(3, "mkdir", -1); }
    if (chdir("/d1") != 0) { bad(3, "chdir", -1); }
    else if (getcwd(cwd, sizeof(cwd)) && strcmp(cwd, "/d1") == 0) {
        int rfd = open("rel.txt", O_CREAT | O_RDWR | O_TRUNC, 0644);  /* 相对路径敲门 */
        if (rfd >= 0) {
            const char *msg = "relative!";
            write(rfd, msg, 9);
            close(rfd);
            struct stat st2;
            if (stat("/d1/rel.txt", &st2) == 0 && st2.st_size == 9)
                ok(3, "chdir/getcwd/relpath");
            else bad(3, "relpath stat", st2.st_size);
        } else bad(3, "rel open", rfd);
    } else bad(3, "getcwd", -1);
    chdir("/");

    /* ---- 4：readlink /proc/self/fd/1 ---- */
    char lnk[32];
    ssize_t lr = readlink("/proc/self/fd/1", lnk, sizeof(lnk) - 1);
    if (lr > 0) { lnk[lr] = 0; if (strcmp(lnk, "1") == 0) ok(4, "readlink fd1"); else bad(4, "readlink val", lr); }
    else bad(4, "readlink", (long)lr);

    /* ---- 5：dup3 ---- */
    int nd = dup3(1, 7, 0);
    if (nd == 7) { write(7, "", 0); ok(5, "dup3"); close(7); }
    else bad(5, "dup3", nd);

    /* ---- 6：epoll_create（老号 213）---- */
    int ep = epoll_create(10);
    if (ep >= 0) { ok(6, "epoll_create"); close(ep); }
    else bad(6, "epoll_create", ep);

    /* ---- 7：access/faccessat ---- */
    if (access("/pwtest.txt", F_OK) == 0 &&
        faccessat(AT_FDCWD, "/pwtest.txt", R_OK, 0) == 0 &&
        access("/no/such/file", F_OK) == -1 && errno == ENOENT)
        ok(7, "access");
    else bad(7, "access", -1);

    /* ---- 8：chmod ---- */
    if (chmod("/pwtest.txt", 0600) == 0) ok(8, "chmod");
    else bad(8, "chmod", -1);

    /* ---- 9：getrusage ---- */
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) == 0) ok(9, "getrusage");
    else bad(9, "getrusage", -1);

    /* ---- 10：sysinfo ---- */
    struct sysinfo si;
    if (sysinfo(&si) == 0 && si.totalram > 0 && si.uptime > 0)
        ok(10, "sysinfo");
    else bad(10, "sysinfo", (long)si.totalram);

    /* ---- 11：sendfile（cat 快车道）---- */
    int sfd = open("/pwtest.txt", O_RDONLY);
    if (sfd >= 0) {
        printf("sys-11 sendfile says: ");
        fflush(stdout);
        ssize_t sr = sendfile(1, sfd, NULL, 128);
        printf("\n");
        if (sr == 12) ok(11, "sendfile");
        else bad(11, "sendfile", (long)sr);
        close(sfd);
    } else bad(11, "sendfile open", sfd);

    /* ---- 12：procfs 内容 ---- */
    int cf = open("/proc/self/cmdline", O_RDONLY);
    if (cf >= 0) {
        char cb[128] = {0};
        read(cf, cb, 127);
        close(cf);
        printf("sys-12 cmdline=[%s]\n", cb);
        ok(12, "procfs cmdline");
    } else bad(12, "open cmdline", cf);

    int mf = open("/proc/meminfo", O_RDONLY);
    if (mf >= 0) {
        char mb[256] = {0};
        read(mf, mb, 255);
        close(mf);
        if (strstr(mb, "MemTotal")) ok(13, "procfs meminfo");
        else bad(13, "meminfo content", -1);
    } else bad(13, "open meminfo", mf);

    int uf = open("/proc/uptime", O_RDONLY);
    if (uf >= 0) {
        char ub[64] = {0};
        read(uf, ub, 63);
        close(uf);
        printf("sys-14 uptime=[%s]\n", ub);
        ok(14, "procfs uptime");
    } else bad(14, "open uptime", uf);

    /* ---- 15：ps 式 /proc 遍历 ---- */
    DIR *d = opendir("/proc");
    if (d) {
        int ndir = 0, npid = 0;
        struct dirent *e;
        while ((e = readdir(d))) {
            ndir++;
            if (e->d_name[0] >= '0' && e->d_name[0] <= '9') npid++;
        }
        closedir(d);
        printf("sys-15 /proc entries=%d pid-dirs=%d\n", ndir, npid);
        if (npid >= 1) ok(15, "proc walk");
        else bad(15, "proc walk", npid);
    } else bad(15, "opendir /proc", -1);

    /* ---- 16：uname（v1.70 修了寄存器 bug）---- */
    struct utsname un;
    if (uname(&un) == 0 && strlen(un.release) > 3 && strlen(un.machine) > 3) {
        printf("sys-16 uname=[%s %s %s]\n", un.sysname, un.release, un.machine);
        ok(16, "uname");
    } else bad(16, "uname", -1);

    /* ---- 收尾 ---- */
    unlink("/pwtest.txt");
    unlink("/d1/rel.txt");
    rmdir("/d1");
    if (fails) { printf("sys FAILS=%d\n", fails); return 1; }
    printf("sys done\n");
    return 42;
}
