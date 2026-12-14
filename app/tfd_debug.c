/* v1.68 临时诊断：绕开 glibc 封装，裸调 timerfd 三件套，
 * 每步打印返回值，定位 settime/到期/read 哪一环断了。
 * 期望：create ret>=120 → settime ret=0 → gettime rem≈0.3s →
 * 睡 0.5s 后 rem=0 → read ret=8 val=1。退出码 5。 */
#include <unistd.h>
#include <stdio.h>

struct ts64 { long sec, nsec; };
struct its64 { struct ts64 interval, value; };

static long sys4(long n, long a, long b, long c, long d) {
    register long r10 __asm__("r10") = d;
    long ret;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10)
                     : "rcx", "r11", "memory");
    return ret;
}

int main(void) {
    long tfd = sys4(283, 1, 0, 0, 0);          /* timerfd_create(MONOTONIC) v1.73 修正号 */
    printf("create ret=%ld\n", tfd);
    if (tfd < 0) return 1;

    struct its64 its = {{0, 0}, {0, 300000000}};
    long r = sys4(286, tfd, 0, (long)&its, 0); /* timerfd_settime 0.3s */
    printf("settime ret=%ld\n", r);

    struct its64 curr;
    r = sys4(287, tfd, (long)&curr, 0, 0);     /* timerfd_gettime */
    printf("gettime ret=%ld rem=%ld.%09ld\n", r, curr.value.sec, curr.value.nsec);

    struct ts64 req = {0, 500000000};          /* 睡 0.5s，闹钟该响了 */
    sys4(35, (long)&req, 0, 0, 0);             /* nanosleep */

    r = sys4(287, tfd, (long)&curr, 0, 0);
    printf("after sleep rem=%ld.%09ld\n", curr.value.sec, curr.value.nsec);

    unsigned long long v = 0;
    long rr = sys4(0, tfd, (long)&v, 8, 0);    /* read(tfd) */
    printf("read ret=%ld val=%llu\n", rr, v);
    return 5;
}
