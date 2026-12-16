/* 宿主机诊断：直接调内核 RSA PKCS#1 验签叶子证书  诊断用 */
#include "../kernel/x509.c"
#include <stdio.h>
#undef main
int main(int argc, char **argv) {
    static u8 der[65536], msg[65536 + 16];
    FILE *f = fopen(argv[1], "rb");
    u32 n = (u32)fread(der, 1, sizeof der, f);
    fclose(f);
    u32 list_len = 3 + n + 2;
    msg[0] = 0;
    msg[1] = (u8)(list_len >> 16); msg[2] = (u8)(list_len >> 8); msg[3] = (u8)list_len;
    msg[4] = (u8)(n >> 16); msg[5] = (u8)(n >> 8); msg[6] = (u8)n;
    xcopy(msg + 7, der, n);
    msg[7 + n] = 0; msg[8 + n] = 0;

    cert_iter it;
    cert_iter_init(&it, msg, 1 + 3 + list_len);
    const u8 *cder; u32 clen;
    cert_iter_next(&it, &cder, &clen);
    x509_cert c;
    int pr = x509_parse(cder, clen, &c);
    fprintf(stderr, "parse rc=%d sig_len=%u tbs_len=%u hash_alg=%d pub_n_len=%u pub_e=%u\n",
            pr, c.sig_len, c.tbs_len, (int)c.hash_alg, c.pub_n_len, c.pub_e);
    if (pr) return 1;

    /* 用每个锚逐一试 */
    for (u32 i = 0; i < N_ANCHORS; i++) {
        if (anchors[i].limbs * 4 != c.sig_len) {
            fprintf(stderr, "anchor[%u] limbs=%u skip (sig_len %u)\n", i, anchors[i].limbs, c.sig_len);
            continue;
        }
        int rc = rsa_pkcs1_verify(c.sig, c.sig_len, c.tbs, c.tbs_len,
                                  anchors[i].n, anchors[i].limbs, 65537u, c.hash_alg);
        fprintf(stderr, "anchor[%u] rsa rc=%d\n", i, rc);
    }
    return 0;
}
