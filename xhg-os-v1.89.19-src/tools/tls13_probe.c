/* 宿主机诊断：对真实站点跑内核 TLS 1.3 客户端，带 DBG 输出
 * 用法: tls13_probe <host> [port]   （host 需先解析成 IP）
 * 诊断用，不入版本 */
#include "../kernel/tls13.c"
#include <netdb.h>
#include <arpa/inet.h>
#undef main

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s host [port]\n", argv[0]); return 2; }
    const char *host = argv[1];
    u16 port = argc > 2 ? (u16)atoi(argv[2]) : 443;
    struct hostent *he = gethostbyname(host);
    if (!he) { fprintf(stderr, "dns fail\n"); return 2; }
    u32 ip = ntohl(*(u32 *)he->h_addr_list[0]);
    fprintf(stderr, "ip=%08x port=%u sni=%s\n", ip, port, host);
    static u8 resp[16384];
    u32 rlen = 0;
    char req[512];
    int rn = snprintf(req, sizeof req,
        "GET / HTTP/1.0\r\nHost: %s\r\nUser-Agent: XHG-OS-probe\r\n\r\n", host);
    int rc = tls13_client(ip, port, host, req, rn, resp, sizeof resp, &rlen);
    fprintf(stderr, "tls13_client rc=%d resp=%u\n", rc, rlen);
    if (rc == 0) {
        u32 show = rlen < 400 ? rlen : 400;
        for (u32 i = 0; i < show; i++) putchar(resp[i] ? resp[i] : '.');
        printf("\n");
    }
    return rc;
}
