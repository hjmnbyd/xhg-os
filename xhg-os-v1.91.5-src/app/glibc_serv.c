/* v1.68：echo 服务器验收——服务端 socket 全家桶
 * socket→bind(1234)→listen→getsockname 核对端口→poll 等客→
 * accept→recv 原样 send 回去（echo），收到 "bye" 收工。
 * 客人从沙箱侧经 QEMU hostfwd 转进来。
 * 期望输出：listening port 1234 → poll=1 revents=1 →
 * accepted fd=100 → got [hello serv] → got [bye] → serv done，
 * 退出码 8。 */
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(void) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) { printf("socket fail\n"); return 1; }

    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(1234);
    a.sin_addr.s_addr = INADDR_ANY;
    if (bind(s, (struct sockaddr *)&a, sizeof(a)) != 0) { printf("bind fail\n"); return 2; }
    if (listen(s, 1) != 0) { printf("listen fail\n"); return 3; }

    struct sockaddr_in me;
    socklen_t ml = sizeof(me);
    getsockname(s, (struct sockaddr *)&me, &ml);
    printf("listening port %d\n", ntohs(me.sin_port));

    struct pollfd pf = { .fd = s, .events = POLLIN, .revents = 0 };
    int pn = poll(&pf, 1, 15000);           /* 最多等 15 秒 */
    printf("poll=%d revents=%d\n", pn, pf.revents);
    if (pn <= 0) return 4;

    struct sockaddr_in peer;
    socklen_t pl = sizeof(peer);
    int c = accept(s, (struct sockaddr *)&peer, &pl);
    if (c < 0) { printf("accept fail\n"); return 5; }
    printf("accepted fd=%d\n", c);

    char buf[128];
    for (;;) {
        ssize_t n = recv(c, buf, sizeof(buf) - 1, 0);
        if (n <= 0) break;
        buf[n] = 0;
        printf("got [%s]\n", buf);
        send(c, buf, n, 0);                 /* 原样回给客人 */
        if (strncmp(buf, "bye", 3) == 0) break;
    }
    close(c);
    close(s);
    printf("serv done\n");
    return 8;
}
