/* v1.68：poll/select 验收——多路等待家族
 * ①空管道 poll(timeout=0) 回 0，fd<0 的项被忽略；
 * ②写进数据后 poll 回 1 项 POLLIN；
 * ③select 空管道超时回 0，写后回 1（glibc 底下走 pselect6）。
 * 期望输出：empty poll=0 → poll=1 revents=1 → select empty=0 →
 * select=1 → read hello poll，退出码 8。 */
#include <poll.h>
#include <sys/select.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    int fds[2];
    pipe(fds);

    /* 1) 空管道看一眼：没有就没有 */
    struct pollfd p[2];
    p[0].fd = fds[0]; p[0].events = POLLIN; p[0].revents = 0;
    p[1].fd = -1;     p[1].events = POLLIN; p[1].revents = 0;
    int n = poll(p, 2, 0);
    printf("empty poll=%d\n", n);                       /* 期望 0 */

    /* 2) 写进数据再看：1 项 POLLIN */
    write(fds[1], "hello poll", 10);
    n = poll(p, 2, 1000);
    printf("poll=%d revents=%d\n", n, p[0].revents);    /* 1, 1 */

    /* 把管道取空，给 select 腾场子 */
    char buf[64];
    n = read(fds[0], buf, sizeof(buf) - 1);
    buf[n] = 0;

    /* 3) select：空管道超时回 0 */
    fd_set r;
    struct timeval tv = { .tv_sec = 0, .tv_usec = 0 };
    FD_ZERO(&r);
    FD_SET(fds[0], &r);
    n = select(fds[0] + 1, &r, NULL, NULL, &tv);
    printf("select empty=%d\n", n);                     /* 期望 0 */

    /* 4) 写后 select：回 1 */
    write(fds[1], "hi", 2);
    FD_ZERO(&r);
    FD_SET(fds[0], &r);
    tv.tv_sec = 1; tv.tv_usec = 0;
    n = select(fds[0] + 1, &r, NULL, NULL, &tv);
    printf("select=%d\n", n);                           /* 期望 1 */
    n = read(fds[0], buf, sizeof(buf) - 1);
    buf[n] = 0;
    printf("read %s\n", buf);
    return 8;
}
