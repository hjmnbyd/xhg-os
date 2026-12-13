/* 宿主机诊断：按 TLS Certificate 消息体格式包装证书后验证
 * 用法: x509_probe3 <cert.der> [host]   诊断用，不入版本 */
#include "../kernel/x509.c"
#include <stdio.h>
#undef main
int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s cert.der [host]\n", argv[0]); return 2; }
    static u8 der[65536], msg[65536 + 16];
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror("open"); return 2; }
    u32 n = (u32)fread(der, 1, sizeof der, f);
    fclose(f);
    /* 构造 Certificate 消息体: [ctx_len=0][3B list_len][3B cert_len][der][2B ext_len=0] */
    u32 list_len = 3 + n + 2;
    msg[0] = 0;
    msg[1] = (u8)(list_len >> 16); msg[2] = (u8)(list_len >> 8); msg[3] = (u8)list_len;
    u32 cl = n;
    msg[4] = (u8)(cl >> 16); msg[5] = (u8)(cl >> 8); msg[6] = (u8)cl;
    xcopy(msg + 7, der, n);
    msg[7 + n] = 0; msg[8 + n] = 0;
    u32 body_len = 1 + 3 + list_len;
    fprintf(stderr, "cert %u bytes -> msg body %u, host=%s\n",
            n, body_len, argc > 2 ? argv[2] : "(none)");
    u64 now = (u64)time(NULL);
    int rc = x509_verify_leaf_host(msg, body_len, now, argc > 2 ? argv[2] : 0);
    fprintf(stderr, "x509_verify_leaf_host rc=%d\n", rc);
    return rc;
}
