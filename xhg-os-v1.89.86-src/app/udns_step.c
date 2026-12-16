/* v1.78 逐步打点：裸 socket/sendto/poll/recvfrom，定位 UDP 路径断点 */
#include <sys/socket.h>
#include <sys/poll.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>

int main(void) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    printf("step socket -> %d errno=%d(%s)\n", fd, errno, strerror(errno));
    if (fd < 0) return 1;

    struct sockaddr_in sa = {0};
    sa.sin_family = AF_INET;
    sa.sin_port = htons(53);
    sa.sin_addr.s_addr = inet_addr("10.0.2.3");

    /* 极简 DNS 查询：example.com A 记录 */
    unsigned char q[37] = {
        0x21,0xac, 0x01,0x00, 0,1, 0,0, 0,0, 0,0,
        7,'e','x','a','m','p','l','e', 3,'c','o','m', 0,
        0,1, 0,1
    };
    int r = sendto(fd, q, sizeof q, 0, (struct sockaddr *)&sa, sizeof sa);
    printf("step sendto -> %d errno=%d(%s)\n", r, errno, strerror(errno));
    if (r < 0) return 2;

    struct pollfd p = { .fd = fd, .events = POLLIN, .revents = 0 };
    r = poll(&p, 1, 5000);
    printf("step poll -> %d revents=%d errno=%d(%s)\n", r, p.revents, errno, strerror(errno));
    if (r <= 0) return 3;

    unsigned char ans[512];
    struct sockaddr_in from;
    socklen_t fl = sizeof from;
    r = recvfrom(fd, ans, sizeof ans, 0, (struct sockaddr *)&from, &fl);
    printf("step recvfrom -> %d errno=%d(%s)\n", r, errno, strerror(errno));
    if (r < 0) return 4;
    printf("step from %s:%d flags=%04x\n", inet_ntoa(from.sin_addr),
           ntohs(from.sin_port), (unsigned)((ans[2]<<8)|ans[3]));
    return 42;
}
