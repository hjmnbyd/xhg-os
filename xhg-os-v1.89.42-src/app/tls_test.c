/* ============================================================
 * XHG OS v1.40 — 兼容层 AI 客户端第一步：TLS 握手验证
 * musl 静态 + mbedTLS 3.5.2，在 XHG OS 的 Linux 兼容层上跑。
 *
 * 干什么：连 example.com:443，完成 TLS 1.2 握手（ECDHE + AES-GCM），
 *   发 GET /，把响应收回来。验证通过（验 CA 证书）才算赢。
 *
 * XHG OS 专属约定（自家 OS 自家定）：
 *   syscall 500 = xhg_resolve(name) → 返回 IPv4（主机序打包成
 *   a.b.c.d 各占一个字节的 u32，同内核 net_dns_ip 的格式），
 *   失败返回负数。兼容层把它翻译成内核 DNS 查询。
 * ============================================================ */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <stdint.h>
#include <mbedtls/net_sockets.h>

#include <mbedtls/entropy.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/error.h>

#include "ca_bundle.h"          /* 根证书 PEM，编译时生成 */

#ifdef XHGOS
/* ---- XHG OS：域名解析走自家 500 号系统调用 ---- */
static long xhg_resolve(const char *name) { return syscall(500, name); }
#endif

/* ---- 自带 BIO：socket 收发直接用 musl 的 send/recv ----
 * 兼容层的 recv 500ms 没数据返回 EAGAIN——mbedTLS 认得
 * WANT_READ，握手循环里再来一次就行。 */
static int my_send(void *ctx, const unsigned char *buf, size_t len) {
    int fd = (int)(long)ctx;
    ssize_t r = send(fd, buf, len, 0);
    if (r < 0) return MBEDTLS_ERR_NET_SEND_FAILED;
    return (int)r;
}
static int my_recv(void *ctx, unsigned char *buf, size_t len, uint32_t timeout) {
    (void)timeout;
    int fd = (int)(long)ctx;
    ssize_t r = recv(fd, buf, len, 0);
    if (r < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK)
            return MBEDTLS_ERR_SSL_WANT_READ;
        return MBEDTLS_ERR_NET_RECV_FAILED;
    }
    return (int)r;
}

static int tcp_connect_ip(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint16_t port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { printf("socket: %s\n", strerror(errno)); return -1; }
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    ((uint8_t *)&sa.sin_addr)[0] = a;    /* 直接按字节摆，绕开 inet_addr */
    ((uint8_t *)&sa.sin_addr)[1] = b;
    ((uint8_t *)&sa.sin_addr)[2] = c;
    ((uint8_t *)&sa.sin_addr)[3] = d;
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        printf("connect: %s\n", strerror(errno));
        close(fd);
        return -1;
    }
    return fd;
}

static void my_verify_cb(void *ctx, mbedtls_x509_crt *crt, int depth,
                         uint32_t *flags) {
    (void)ctx;
    char nm[256];
    mbedtls_x509_dn_gets(nm, sizeof(nm), &crt->subject);
    printf("    [verify cb] depth=%d flags=0x%08X subject=%s\n", depth, (unsigned)*flags, nm);
    mbedtls_x509_dn_gets(nm, sizeof(nm), &crt->issuer);
    printf("    [verify cb]   issuer=%s\n", nm);
}

static void dump_mbedtls_err(int ret) {
    char err[256];
    mbedtls_strerror(ret, err, sizeof(err));
    printf("mbedtls: -0x%04X %s\n", (unsigned)-ret, err);
}

int main(int argc, char **argv) {
    const char *hostname = (argc > 1) ? argv[1] : "info.cern.ch";
    const char *path     = (argc > 2) ? argv[2] : "/";
    uint8_t ip[4] = {0, 0, 0, 0};

    /* ---- 1. 域名换地址 ---- */
#ifdef XHGOS
    long r = xhg_resolve(hostname);
    if (r <= 0) { printf("resolve %s failed (%ld)\n", hostname, r); return 1; }
    ip[0] = (r >> 24) & 0xFF; ip[1] = (r >> 16) & 0xFF;
    ip[2] = (r >> 8) & 0xFF;  ip[3] = r & 0xFF;
    printf("[1] dns: %s = %u.%u.%u.%u\n", hostname, ip[0], ip[1], ip[2], ip[3]);
#else
    /* 沙箱/普通 Linux：走 getaddrinfo（测试用） */
    {
        struct sockaddr_in sa;
        memset(&sa, 0, sizeof(sa));
        sa.sin_family = AF_INET;
        if (inet_pton(AF_INET, hostname, &sa.sin_addr) != 1) {
            printf("resolve %s: use IP directly on host\n", hostname);
            return 1;
        }
        uint32_t x = ntohl(sa.sin_addr.s_addr);
        ip[0] = x >> 24; ip[1] = (x >> 16) & 0xFF;
        ip[2] = (x >> 8) & 0xFF; ip[3] = x & 0xFF;
        printf("[1] dns: %s = %u.%u.%u.%u\n", hostname, ip[0], ip[1], ip[2], ip[3]);
    }
#endif

    /* ---- 2. TCP 连上 443 ---- */
    int fd = tcp_connect_ip(ip[0], ip[1], ip[2], ip[3], 443);
    if (fd < 0) return 1;
    printf("[2] tcp connected\n");

    /* ---- 3. mbedTLS 家当摆开 ---- */
    int ret;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_x509_crt cacert;

    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&ctr_drbg);
    mbedtls_ssl_init(&ssl);
    mbedtls_ssl_config_init(&conf);
    mbedtls_x509_crt_init(&cacert);

    /* ---- DEBUG：熵源三件套逐个验 ---- */
    {
        int fd = open("/dev/urandom", O_RDONLY);
        printf("dbg: open urandom fd=%d errno=%d\n", fd, errno);
        unsigned char tmp[32];
        long r = syscall(318, tmp, 8, 0);
        printf("dbg: getrandom r=%ld b0=%02x\n", r, tmp[0]);
        if (fd >= 0) {
            ssize_t rr = read(fd, tmp, 32);
            printf("dbg: read urandom r=%zd errno=%d\n", (ssize_t)rr, errno);
            close(fd);
        }
        FILE *fp = fopen("/dev/urandom", "rb");
        printf("dbg: fopen=%p\n", (void *)fp);
        if (fp) {
            size_t got = fread(tmp, 1, 32, fp);
            printf("dbg: fread got=%zu\n", got);
            fclose(fp);
        }
        int fd2 = open("/dev/urandom", O_RDONLY);
        struct { void *base; size_t len; } iov2[2] = {
            { tmp, 16 }, { tmp + 16, 16 } };
        long rv = syscall(19, fd2, iov2, 2);
        printf("dbg: readv r=%ld b0=%02x b16=%02x\n", rv, tmp[0], tmp[16]);
        close(fd2);
        int er = mbedtls_entropy_gather(&entropy);
        printf("dbg: entropy_gather ret=-0x%04X\n", (unsigned)-er);
    }

    if ((ret = mbedtls_ctr_drbg_seed(&ctr_drbg, mbedtls_entropy_func,
                                     &entropy, NULL, 0)) != 0) {
        printf("drbg seed failed\n"); dump_mbedtls_err(ret); return 1;
    }
    if ((ret = mbedtls_x509_crt_parse(&cacert,
                                      (const unsigned char *)CA_BUNDLE_PEM,
                                      sizeof(CA_BUNDLE_PEM))) != 0) {
        printf("ca parse failed: -0x%04X\n", (unsigned)-ret); return 1;
    }
    { char nm[256]; mbedtls_x509_dn_gets(nm, sizeof(nm), &cacert.subject);
      printf("[3] ca bundle ok, ca subject: %s\n", nm); }

    if ((ret = mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT,
                                           MBEDTLS_SSL_TRANSPORT_STREAM,
                                           MBEDTLS_SSL_PRESET_DEFAULT)) != 0) {
        printf("conf defaults failed\n"); dump_mbedtls_err(ret); return 1;
    }
    mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_verify(&conf, my_verify_cb, NULL);
    { const char *alpn[] = { "http/1.1", NULL };   /* 出口代理爱看 ALPN */
      mbedtls_ssl_conf_alpn_protocols(&conf, alpn); }
    mbedtls_ssl_conf_ca_chain(&conf, &cacert, NULL);
    mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &ctr_drbg);
    if ((ret = mbedtls_ssl_setup(&ssl, &conf)) != 0) {
        printf("ssl setup failed\n"); dump_mbedtls_err(ret); return 1;
    }
    /* 主机名：SNI 用它打招呼，证书验证也拿它对名字 */
    if ((ret = mbedtls_ssl_set_hostname(&ssl, hostname)) != 0) {
        printf("set hostname failed\n"); dump_mbedtls_err(ret); return 1;
    }
    mbedtls_ssl_set_bio(&ssl, (void *)(long)fd, my_send, NULL, my_recv);

    /* ---- 4. 握手（EAGAIN 就再来，别的错就认输） ---- */
    printf("[4] tls handshake...\n");
    while ((ret = mbedtls_ssl_handshake(&ssl)) != 0) {
        if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE)
            continue;
        printf("handshake failed\n"); dump_mbedtls_err(ret);
        printf("verify_result = 0x%08X\n", (unsigned)mbedtls_ssl_get_verify_result(&ssl));
        { const mbedtls_x509_crt *peer = mbedtls_ssl_get_peer_cert(&ssl);
          if (peer) { char nm[256]; mbedtls_x509_dn_gets(nm, sizeof(nm), &peer->subject); printf("peer subject: %s\n", nm); mbedtls_x509_dn_gets(nm, sizeof(nm), &peer->issuer); printf("peer issuer : %s\n", nm); } }
        return 1;
    }
    printf("[4] handshake ok: %s / %s\n",
           mbedtls_ssl_get_version(&ssl), mbedtls_ssl_get_ciphersuite(&ssl));
    printf("    cert cn check: verify=0x%08X (0 = clean)\n",
           (unsigned)mbedtls_ssl_get_verify_result(&ssl));

    /* ---- 5. GET / 收响应 ---- */
    char req[256];
    int reqn = snprintf(req, sizeof(req),
                        "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: XHG-OS/1.40\r\n"
                        "Connection: close\r\n\r\n", path, hostname);
    while ((ret = mbedtls_ssl_write(&ssl, (const unsigned char *)req, reqn)) <= 0) {
        if (ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE) {
            printf("write failed\n"); dump_mbedtls_err(ret); return 1;
        }
    }
    printf("[5] GET %s sent (%d bytes)\n", path, ret);

    unsigned char buf[4096];
    size_t total = 0, head = 0;
    for (;;) {
        int n = mbedtls_ssl_read(&ssl, buf, sizeof(buf));
        if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE)
            continue;
        if (n <= 0) break;                       /* 对方收摊或出错 */
        if (total == 0) {                        /* 第一包：状态行打出来 */
            head = (n < 64) ? (size_t)n : 64;
            printf("    first bytes: ");
            if (1) { for (int k = 0; k < n && k < 600; k++) putchar(buf[k] >= 32 && buf[k] < 127 ? buf[k] : '\n'); }
            for (int k = 0; k < (int)head; k++)
                putchar((buf[k] >= 32 && buf[k] < 127) ? buf[k] : '.');
            printf("\n");
        }
        total += (size_t)n;
        if (total > 1024 * 1024) break;
    }
    printf("[6] done: %lu bytes over TLS\n", (unsigned long)total);

    mbedtls_ssl_close_notify(&ssl);
    close(fd);
    mbedtls_ssl_free(&ssl);
    mbedtls_ssl_config_free(&conf);
    mbedtls_x509_crt_free(&cacert);
    mbedtls_ctr_drbg_free(&ctr_drbg);
    mbedtls_entropy_free(&entropy);
    printf(total > 0 ? "TLS-OK\n" : "TLS-EMPTY\n");
    return total > 0 ? 0 : 1;
}
