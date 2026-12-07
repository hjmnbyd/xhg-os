/* v1.21：glibc 网络演示 —— 在 MiniOS 兼容层上真正上网
 * 流程：socket → connect(10.0.2.2:8000) → 发 HTTP GET →
 *       循环 recv 打印 → 统计字节数 → close。
 * 10.0.2.2 是 QEMU user-net 里「宿主机」的固定地址，
 * 沙箱测试时宿主机 8000 端口起一个 python http.server。 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

int main(void) {
    printf("[net] hello from glibc on MiniOS!\n");

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { printf("[net] socket failed\n"); return 1; }
    printf("[net] socket ok, fd=%d\n", fd);

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(8000);
    sa.sin_addr.s_addr = inet_addr("10.0.2.2");

    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        printf("[net] connect failed\n"); return 1;
    }
    printf("[net] connected to 10.0.2.2:8000\n");

    const char *req =
        "GET /hello.txt HTTP/1.0\r\n"
        "Host: 10.0.2.2\r\n"
        "Connection: close\r\n"
        "\r\n";
    if (send(fd, req, strlen(req), 0) < 0) {
        printf("[net] send failed\n"); return 1;
    }
    printf("[net] HTTP request sent (%d bytes)\n", (int)strlen(req));

    char buf[512];
    int total = 0, n;
    printf("[net] ---- server says ----\n");
    while ((n = recv(fd, buf, sizeof(buf), 0)) > 0) {
        fwrite(buf, 1, n, stdout);
        total += n;
    }
    printf("\n[net] ---- end (%d bytes) ----\n", total);

    close(fd);
    printf("[net] closed. networking works!\n");
    return 0;
}
