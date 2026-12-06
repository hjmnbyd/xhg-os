/* ============================================================
 * XHG OS v1.51 — /aik.txt 加密小工具（主机端）
 * 用法：aikcrypt <密钥文件>   输出一行 XAIK1 密文（mwrite 直接用）
 * 与 app/aik_crypt.h 同一套零件：Turbo X 派生设备钥匙 +
 * XHG-256 主线 MT19937 密钥流。诊断用，不入版本。
 * ============================================================ */
#include <stdio.h>
#include <stdlib.h>
#include "../app/aik_crypt.h"

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : "/tmp/.aik";
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return 1; }
    u8 key[200];
    int n = (int)fread(key, 1, sizeof key - 1, f);
    fclose(f);
    if (n <= 0) { fprintf(stderr, "empty key file\n"); return 1; }
    while (n > 0 && (key[n-1] == '\n' || key[n-1] == '\r' || key[n-1] == ' '))
        n--;
    if (n <= 0) { fprintf(stderr, "empty key\n"); return 1; }
    key[n] = 0;

    u8 nonce[AIK_NONCE];
    FILE *ur = fopen("/dev/urandom", "rb");
    if (!ur || fread(nonce, 1, AIK_NONCE, ur) != AIK_NONCE) {
        fprintf(stderr, "no urandom\n"); if (ur) fclose(ur); return 1;
    }
    fclose(ur);

    char out[600];
    int olen = aik_encrypt(nonce, key, n, out);
    if (olen < 0) { fprintf(stderr, "encrypt failed\n"); return 1; }
    printf("%s\n", out);
    return 0;
}
