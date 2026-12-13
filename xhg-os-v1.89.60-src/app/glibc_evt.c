/* v1.68：eventfd/timerfd 验收——计数器与闹钟
 * eventfd 挂 epoll：空时 wait 回 0，write(5) 后回 1 项
 * （data=888），read 取走 5、计数清零后再 wait 回 0。
 * timerfd 定 0.3 秒一次性闹钟挂同一 epoll：到点 wait 回 1 项
 * （data=999），read 回到期次数 1。
 * 期望输出：efd empty n=0 → efd n=1 data=888 → efd read=5 →
 * efd after read n=0 → tfd n=1 data=999 → tfd expirations=1 →
 * evt done，退出码 9。 */
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/timerfd.h>
#include <unistd.h>
#include <stdio.h>

int main(void) {
    int ep = epoll_create1(0);
    int efd = eventfd(0, 0);

    struct epoll_event ev;
    ev.events = EPOLLIN;
    ev.data.u64 = 888;
    epoll_ctl(ep, EPOLL_CTL_ADD, efd, &ev);

    struct epoll_event out[4];
    int n = epoll_wait(ep, out, 4, 0);
    printf("efd empty n=%d\n", n);                      /* 期望 0 */

    unsigned long long val = 5;
    write(efd, &val, 8);                                /* 计数器 +5 */
    n = epoll_wait(ep, out, 4, 1000);
    printf("efd n=%d data=%lu\n", n,
           (unsigned long)out[0].data.u64);             /* 1, 888 */

    unsigned long long v = 0;
    read(efd, &v, 8);
    printf("efd read=%llu\n", v);                       /* 期望 5 */
    n = epoll_wait(ep, out, 4, 0);
    printf("efd after read n=%d\n", n);                 /* 期望 0 */

    /* timerfd：0.3 秒一次性闹钟，跟 eventfd 挂同一个 epoll */
    int tfd = timerfd_create(CLOCK_MONOTONIC, 0);
    ev.events = EPOLLIN;
    ev.data.u64 = 999;
    epoll_ctl(ep, EPOLL_CTL_ADD, tfd, &ev);
    struct itimerspec its;
    its.it_interval.tv_sec = 0;  its.it_interval.tv_nsec = 0;
    its.it_value.tv_sec = 0;     its.it_value.tv_nsec = 300000000;
    timerfd_settime(tfd, 0, &its, NULL);

    n = epoll_wait(ep, out, 4, 2000);
    printf("tfd n=%d data=%lu\n", n,
           (unsigned long)out[0].data.u64);             /* 1, 999 */
    v = 0;
    read(tfd, &v, 8);
    printf("tfd expirations=%llu\n", v);                /* 期望 1 */
    printf("evt done\n");
    return 9;
}
