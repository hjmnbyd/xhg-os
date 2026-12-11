/* v1.73 验收：系统调用表对齐真 Linux x86-64（373 号全覆盖）。
 * 覆盖：修错号（gettimeofday=96 / timerfd=283/286/287）、新功能
 * （creat/getdents32/preadv/pwritev/copy_file_range/socketpair/
 * sendmsg/recvmsg/time/clock_getres/getrlimit/times/getresuid/
 * getpgid/prctl/sched_getaffinity/getcpu/statfs/umask）、
 * -EPERM 口径（mount/ptrace）、-ENOSYS 口径（io_setup）。
 * 期望输出 21 行全 PASS，最后 v173 done，退出码 73。 */
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <time.h>
#include <sys/time.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/prctl.h>
#include <sched.h>
#include <errno.h>
#include <sys/times.h>
#include <sys/statfs.h>

static int fails = 0;
#define CHECK(name, cond) do { \
    int _ok = (cond);   /* 只求值一次：cond 里有 read/umask 等副作用 */ \
    printf("%s %s\n", _ok ? "PASS" : "FAIL", name); \
    if (!_ok) fails++; \
} while (0)

int main(void) {
    /* 1. gettimeofday：v1.73 前挂在 31 号（shmctl 的位置），glibc
     *    走 96 号一直拿 -ENOSYS。现在真墙钟该回 2026 年。 */
    struct timeval tv;
    gettimeofday(&tv, NULL);
    CHECK("gettimeofday(96) wall", tv.tv_sec > 1767000000UL);  /* 2025-12 后 */

    /* 2. time(201) */
    time_t now = time(NULL);
    CHECK("time(201)", now > 1767000000UL);

    /* 3. clock_getres(229) */
    struct timespec res;
    clock_getres(CLOCK_MONOTONIC, &res);
    CHECK("clock_getres(229)", res.tv_nsec == 10000000UL);

    /* 4. creat(85) + write + read 回读 */
    int fd = creat("v173.txt", 0644);
    CHECK("creat(85)", fd >= 0);
    const char *msg = "hello v173";
    CHECK("write", write(fd, msg, 10) == 10);
    close(fd);
    char buf[32] = {0};
    fd = open("v173.txt", O_RDONLY);
    CHECK("reopen", fd >= 0 && read(fd, buf, 10) == 10);
    close(fd);
    CHECK("creat content", strcmp(buf, "hello v173") == 0);

    /* 5. getdents(78)：32 位目录项，读 / 应至少拿到一项 */
    int dfd = open("/", O_RDONLY | O_DIRECTORY);
    char dbuf[1024];
    long n32 = syscall(78, dfd, dbuf, sizeof(dbuf));
    CHECK("getdents(78)", n32 > 0);
    if (n32 > 0) {
        /* 第一项的 d_name 在 +18，应是 "." 或 ".." 或普通名 */
        const char *nm = dbuf + 18;
        CHECK("getdents name", nm[0] == '.' || (nm[0] >= 'a' && nm[0] <= 'z'));
    }
    close(dfd);

    /* 6. preadv(295)/pwritev(296)：散读聚写 */
    fd = open("v173.txt", O_RDWR);
    struct iovec iov[2];
    char a[6] = {0}, b[6] = {0};
    iov[0].iov_base = a; iov[0].iov_len = 5;
    iov[1].iov_base = b; iov[1].iov_len = 5;
    long rn = preadv(fd, iov, 2, 0);
    CHECK("preadv(295)", rn == 10 && strcmp(a, "hello") == 0 && strcmp(b, " v173") == 0);
    const char *w1 = "HELLO", *w2 = "V173!";
    iov[0].iov_base = (void *)w1; iov[0].iov_len = 5;
    iov[1].iov_base = (void *)w2; iov[1].iov_len = 5;
    long wn = pwritev(fd, iov, 2, 0);
    CHECK("pwritev(296)", wn == 10);
    char back[16] = {0};
    pread(fd, back, 10, 0);
    CHECK("pwritev content", strcmp(back, "HELLOV173!") == 0);
    close(fd);

    /* 7. copy_file_range(326)：内核态搬字节 */
    int src = open("v173.txt", O_RDONLY);
    int dst = creat("v173b.txt", 0644);
    loff_t off_in = 0, off_out = 0;
    long copied = syscall(326, src, &off_in, dst, &off_out, 10, 0);
    CHECK("copy_file_range(326)", copied == 10);
    close(src); close(dst);

    /* 8. socketpair(53)：拿管道凑的一对，写读互通 */
    int sv[2];
    CHECK("socketpair(53)", socketpair(1, 1, 0, sv) == 0);
    write(sv[0], "pair", 4);
    char pb[8] = {0};
    CHECK("socketpair io", read(sv[1], pb, 4) == 4 && strcmp(pb, "pair") == 0);
    close(sv[0]); close(sv[1]);

    /* 9. sendmsg(46)/recvmsg(47)：msghdr 聚发散收（管道） */
    int mp[2];
    pipe(mp);
    struct msghdr sm;
    memset(&sm, 0, sizeof(sm));
    struct iovec siov = { (void *)"msgmsg", 6 };
    sm.msg_iov = &siov; sm.msg_iovlen = 1;
    CHECK("sendmsg(46)", sendmsg(mp[1], &sm, 0) == 6);
    struct msghdr rm;
    memset(&rm, 0, sizeof(rm));
    char rbuf[8] = {0};
    struct iovec riov = { rbuf, 6 };
    rm.msg_iov = &riov; rm.msg_iovlen = 1;
    CHECK("recvmsg(47)", recvmsg(mp[0], &rm, 0) == 6 && strcmp(rbuf, "msgmsg") == 0);
    close(mp[0]); close(mp[1]);

    /* 10. getrlimit(97)：全无限 */
    struct rlimit rl;
    CHECK("getrlimit(97)", getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_cur == RLIM_INFINITY);

    /* 11. times(100) */
    struct tms tms;
    CHECK("times(100)", times(&tms) >= 0);

    /* 12. getresuid(118)：三个身份一个样 */
    uid_t ruid, euid, suid;
    CHECK("getresuid(118)", getresuid(&ruid, &euid, &suid) == 0 && ruid == euid && euid == suid);

    /* 13. getpgid(111/121) */
    CHECK("getpgrp(111)", getpgrp() > 0 && getpgid(0) == getpgrp());

    /* 14. prctl(157)：PR_SET_NAME/GET_NAME */
    prctl(PR_SET_NAME, "v173", 0, 0, 0);
    char nm[16] = {0};
    prctl(PR_GET_NAME, nm, 0, 0, 0);
    CHECK("prctl(157) name", strcmp(nm, "v173") == 0);

    /* 15. sched_getaffinity(204)/getcpu(309) */
    cpu_set_t set;
    /* glibc 包装成功回 0（内核回字节数），掩码第 0 位该亮 */
    long aff = sched_getaffinity(0, sizeof(set), &set);
    CHECK("sched_getaffinity(204)", aff == 0 && (*(volatile unsigned long *)&set & 1));
    unsigned cpu = 999, node = 999;
    CHECK("getcpu(309)", syscall(309, &cpu, &node, 0) == 0 && cpu == 0);

    /* 16. statfs(137) */
    struct statfs sfs;
    CHECK("statfs(137)", statfs("/", &sfs) == 0 && sfs.f_bsize == 4096);

    /* 17. umask(95)：真记账 */
    mode_t old = umask(077);
    CHECK("umask(95)", old == 022 && umask(022) == 077);

    /* 18. -EPERM 口径：mount(165)/ptrace(101) */
    errno = 0;
    syscall(165, "/", "/", 0, 0, 0);
    CHECK("mount(165) EPERM", errno == EPERM);
    errno = 0;
    syscall(101, 0, 0, 0, 0, 0);
    CHECK("ptrace(101) EPERM", errno == EPERM);

    /* 19. -ENOSYS 口径：io_setup(206) 真内核也没有 */
    errno = 0;
    syscall(206, 1, 0);
    CHECK("io_setup(206) ENOSYS", errno == ENOSYS);

    /* 20. flock(73)/fsync(74)：装成功 */
    fd = open("v173.txt", O_RDONLY);
    CHECK("flock(73)/fsync(74)", flock(fd, 1) == 0 && fsync(fd) == 0);
    close(fd);

    /* 21. 新老调用共存：getcwd/chdir（v1.70 老）+ getdents64（v1.25 老） */
    char cwd[64];
    CHECK("getcwd legacy", getcwd(cwd, sizeof(cwd)) != NULL);

    printf("%s v173 done\n", fails ? "WITH FAIL" : "ALL");
    return 73;
}
