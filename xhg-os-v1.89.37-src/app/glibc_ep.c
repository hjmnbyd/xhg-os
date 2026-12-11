/* v1.67：epoll 验收——就绪通知
 * 建 epoll 实例，挂管道读端；空管道 epoll_wait(timeout=0)
 * 应回 0；写端写进 "hello epoll" 后 epoll_wait 应回 1 项
 * （EPOLLIN=1，data=777），read 取走打印。
 * 期望输出：n=0 → n=1 ev=1 data=777 → read hello epoll，
 * 退出码 7。 */
#include <sys/epoll.h>
#include <unistd.h>
#include <stdio.h>

int main(void) {
    int ep = epoll_create1(0);
    int fds[2];
    pipe(fds);

    struct epoll_event ev;
    ev.events = EPOLLIN;
    ev.data.u64 = 777;
    epoll_ctl(ep, EPOLL_CTL_ADD, fds[0], &ev);

    struct epoll_event out[4];
    int n = epoll_wait(ep, out, 4, 0);
    printf("empty n=%d\n", n);              /* 期望 0 */

    write(fds[1], "hello epoll", 11);

    n = epoll_wait(ep, out, 4, 1000);
    printf("n=%d ev=%u data=%lu\n", n,
           (unsigned)out[0].events, (unsigned long)out[0].data.u64);

    char buf[64];
    int r = read(fds[0], buf, sizeof(buf) - 1);
    buf[r] = 0;
    printf("read %s\n", buf);
    return 7;
}
