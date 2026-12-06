/* 宿主机诊断：用内核 x509 验证真实证书文件
 * 用法: x509_probe <cert.der> [host]   诊断用，不入版本 */
#include "../kernel/x509.c"
#include <stdio.h>
#undef main
int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s cert.der [host]\n", argv[0]); return 2; }
    static u8 der[65536];
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror("open"); return 2; }
    u32 n = (u32)fread(der, 1, sizeof der, f);
    fclose(f);
    fprintf(stderr, "cert %u bytes, host=%s\n", n, argc > 2 ? argv[2] : "(none)");
    /* now: 2026-12-03 ≈ 1793750400 + 当前时刻，直接用 time(NULL) */
    u64 now = (u64)time(NULL);
    int rc = x509_verify_leaf_host(der, n, now, argc > 2 ? argv[2] : 0);
    fprintf(stderr, "x509_verify_leaf_host rc=%d\n", rc);
    return rc;
}
