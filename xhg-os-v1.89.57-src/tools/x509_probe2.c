/* 宿主机诊断：逐步定位 x509 验证失败层  诊断用，不入版本 */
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

    cert_iter it;
    int rc = cert_iter_init(&it, der, n);
    fprintf(stderr, "cert_iter_init rc=%d\n", rc);
    if (rc) return 1;
    const u8 *cder; u32 clen;
    int cnt = 0;
    while ((rc = cert_iter_next(&it, &cder, &clen)) > 0) {
        fprintf(stderr, "cert[%d] len=%u\n", cnt++, clen);
        x509_cert c;
        int pr = x509_parse(cder, clen, &c);
        fprintf(stderr, "  x509_parse rc=%d\n", pr);
        if (pr == X509_OK) {
            fprintf(stderr, "  pub_n_len=%u pub_e=%u hash_alg=%d sig_len=%u tbs_len=%u\n",
                    c.pub_n_len, c.pub_e, (int)c.hash_alg, c.sig_len, c.tbs_len);
        }
    }
    fprintf(stderr, "iter done, certs=%d last rc=%d\n", cnt, rc);

    /* 只对第一张做 san_match */
    if (argc > 2) {
        cert_iter it2;
        cert_iter_init(&it2, der, n);
        const u8 *d2; u32 l2;
        cert_iter_next(&it2, &d2, &l2);
        x509_cert c2;
        if (x509_parse(d2, l2, &c2) == X509_OK) {
            int sm = san_match(&c2, argv[2]);
            fprintf(stderr, "san_match rc=%d\n", sm);
        }
    }
    u64 now = (u64)time(NULL);
    int vr = x509_verify_chain(der, n, now);
    fprintf(stderr, "x509_verify_chain rc=%d\n", vr);
    return 0;
}
