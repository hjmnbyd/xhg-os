/* v1.78 验收：musl 常规 UDP socket 路径——getaddrinfo 走标准
 * socket(AF_INET, SOCK_DGRAM)/sendto/recvfrom 问 DNS，不再依赖
 * 500 号后门。解析出 IP 打印后 exit 42。 */
#include <sys/socket.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>

int main(void) {
    struct addrinfo hints = {0}, *res = 0;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    int rc = getaddrinfo("example.com", "80", &hints, &res);
    if (rc != 0 || !res) {
        printf("udns: getaddrinfo fail rc=%d\n", rc);
        return 1;
    }
    char ip[64] = "?";
    if (res->ai_addr) {
        unsigned char *a = (unsigned char *)&((struct sockaddr_in *)res->ai_addr)->sin_addr;
        snprintf(ip, sizeof ip, "%u.%u.%u.%u", a[0], a[1], a[2], a[3]);
    }
    printf("udns: example.com = %s\n", ip);
    return 42;
}
