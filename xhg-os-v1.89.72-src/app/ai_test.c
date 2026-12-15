/* ============================================================
 * XHG OS v1.43 — AI 客户端第三步：改走内核 TLS（甩掉 mbedTLS）
 * musl 静态编译，网络全权交给内核：501 号 xhg_https 系统调用
 * （内核做 DNS + TLS 1.3 握手 + 加密收发——全自研密码栈闭环，
 * 用户态只管拼请求、抠回答，二进制从 ~34 万行依赖瘦身到几 KB）。
 *
 * 干什么：`ai 你好` → 内核连 open.bigmodel.cn:443 完成 TLS 1.3，
 *   POST /api/paas/v4/chat/completions，把回答抠出来打印。
 *
 * 密钥从哪来（都不进代码）：
 *   1) 环境变量 AIK（测试用：export AIK=dummy-key）
 *   2) MFS 配置文件 /aik.txt（正式用：su 后 mwrite /aik.txt <密钥>）
 * ============================================================ */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include "../app/aik_crypt.h"

#define AI_HOST    "open.bigmodel.cn"
#define AI_PATH    "/api/paas/v4/chat/completions"
#define AI_MODEL   "glm-4-flash"        /* 智谱免费档；4.7-flash 限流严重，换 4-flash */
#define AI_KEYFILE "/aik.txt"

/* 501 号系统调用的交代单（与内核 linuxabi.c 的布局一一对应）：
 * 内核干完活把 resp_len / status 写回来，返回 0=成功，
 * 负数=内核错误码减 100（-101 TCP、-102 解析、-107 DNS……）。 */
struct xhg_https {
    const char *host;        /* +0  域名（内核负责 DNS） */
    unsigned short port;     /* +8  端口 */
    const char *req;         /* +16 完整 HTTP 请求原文 */
    unsigned req_len;        /* +24 */
    char *resp;              /* +32 响应缓冲（内核填） */
    unsigned resp_max;       /* +40 */
    unsigned resp_len;       /* +44 出参 */
    int status;              /* +48 出参：HTTP 状态码 */
};

static long xhg_https(struct xhg_https *r) { return syscall(501, r); }

static int g_raw = 0;                    /* v1.59：raw 模式（定义在下方） */

/* ---- 密钥：先环境变量 AIK，再 /aik.txt（支持 XHG-256 加密格式
 *      XAIK1，app/aik_crypt.h 解密）；都不在就教用户怎么配 ---- */
static int load_key(char *out, int outsz) {
    const char *env = getenv("AIK");
    if (env && env[0]) {
        snprintf(out, outsz, "%s", env);
        if (!g_raw) printf("[key] from env AIK (%d chars)\n", (int)strlen(env));
        return 0;
    }
    int fd = open(AI_KEYFILE, O_RDONLY);
    if (fd >= 0) {
        int n = (int)read(fd, out, outsz - 1);
        close(fd);
        if (n > 0) {
            out[n] = 0;
            while (n > 0 && (out[n-1] == '\n' || out[n-1] == '\r' ||
                             out[n-1] == ' ')) out[--n] = 0;
            if (n > 0) {
                /* v1.51：XAIK1 = XHG-256 主线密钥流加密的密钥（静态防看） */
                if (out[0] == 'X' && out[1] == 'A' && out[2] == 'I' &&
                    out[3] == 'K' && out[4] == '1') {
                    static u8 dec[256];
                    int dn = aik_decrypt(out, dec, sizeof dec - 1);
                    if (dn <= 0) {
                        printf("[key] %s: XAIK1 decrypt failed\n", AI_KEYFILE);
                        return -1;
                    }
                    dec[dn] = 0;
                    memcpy(out, dec, (size_t)dn + 1);
                    printf("[key] from %s (XHG-256 encrypted, %d chars)\n",
                           AI_KEYFILE, dn);
                    return 0;
                }
                printf("[key] from %s (%d chars)\n", AI_KEYFILE, n);
                return 0;
            }
        }
    }
    printf("no API key. 两种放法（密钥别写进代码、别发给别人）：\n"
           "  1) export AIK=<你的密钥>   （临时）\n"
           "  2) su 后: mwrite %s <你的密钥>   （存盘，重启还在）\n", AI_KEYFILE);
    return -1;
}

/* ---- JSON 里最起码的转义：引号和反斜杠 ---- */
static int json_escape(const char *in, char *out, int outsz) {
    int o = 0;
    for (int i = 0; in[i] && o < outsz - 3; i++) {
        if (in[i] == '"' || in[i] == '\\') out[o++] = '\\';
        out[o++] = in[i];
    }
    out[o] = 0;
    return o;
}

/* ---- 从响应体里抠 content 字段（骨架版：不引 JSON 库） ----
 * v1.59：raw 模式（aiagent 用）——只吐回答正文，别的全闭嘴，
 * 让调用方好解析。 */

static void print_answer(const char *body) {
    const char *p = strstr(body, "\"content\":\"");
    if (!p) {
        printf("[ai] body(no content field):\n%s\n", body);
        return;
    }
    p += strlen("\"content\":\"");
    if (!g_raw) printf("[ai] ");
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'n') { putchar('\n'); p++; continue; }
            if (*p == '"') { putchar('"'); p++; continue; }
            if (*p == '\\') { putchar('\\'); p++; continue; }
        }
        putchar(*p++);
    }
    printf("\n");
}

int main(int argc, char **argv) {
    int argi = 1;
    if (argc >= 2 && argv[1][0] == '-' && argv[1][1] == 'r' && !argv[1][2]) {
        g_raw = 1;                       /* v1.59：raw 模式，只吐正文 */
        argi = 2;
    }
    if (argc <= argi) {
        printf("usage: ai <问题...>   （比如: ai 用一句话介绍操作系统）\n");
        return 1;
    }
    char q[512]; int qn = 0;
    for (int i = argi; i < argc && qn < (int)sizeof(q) - 2; i++) {
        if (i > argi) q[qn++] = ' ';
        int w = snprintf(q + qn, sizeof(q) - qn, "%s", argv[i]);
        if (w < 0) break;
        qn += w;
    }
    q[qn] = 0;

    char key[160];
    if (load_key(key, sizeof(key)) != 0) return 1;

    /* ---- 1. 拼 JSON 与 HTTP 请求（HTTP/1.0：服务器回完就关，
     *        内核按关连接收尾，不用数 chunked） ---- */
    char qesc[1024];
    json_escape(q, qesc, sizeof(qesc));
    char body[1536];
    int bodyn = snprintf(body, sizeof(body),
        "{\"model\":\"" AI_MODEL "\",\"messages\":[{\"role\":\"user\","
        "\"content\":\"%s\"}]}", qesc);
    static char req[2048];
    int reqn = snprintf(req, sizeof(req),
        "POST " AI_PATH " HTTP/1.0\r\n"
        "Host: " AI_HOST "\r\n"
        "User-Agent: XHG-OS/1.43\r\n"
        "Authorization: Bearer %s\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: %d\r\n"
        "Connection: close\r\n\r\n"
        "%s", key, bodyn, body);

    /* ---- 2. 全权委托内核：DNS + TLS 1.3 + 收发一把抓 ---- */
    static char resp[16384];
    struct xhg_https rq;
    rq.host = AI_HOST;
    rq.port = 443;
    rq.req = req;
    rq.req_len = (unsigned)reqn;
    rq.resp = resp;
    rq.resp_max = sizeof(resp) - 1;
    if (!g_raw) printf("[1] kernel TLS 1.3 -> %s:443 ...\n", AI_HOST);
    long rc = xhg_https(&rq);
    if (rc != 0) {
        printf("kernel tls failed: %ld (%s)\n", rc,
               rc == -107 ? "DNS" :
               rc == -101 ? "TCP"  :
               rc == -102 ? "PARSE" :
               rc == -104 ? "FINISHED" :
               rc == -105 ? "AEAD" : "TLS");
        return 1;
    }
    if (!g_raw) printf("[2] HTTP %u, %u bytes over kernel TLS 1.3\n",
           rq.status, rq.resp_len);
    resp[rq.resp_len] = 0;

    /* ---- 3. 抠状态与回答 ---- */
    char *bodyp = strstr(resp, "\r\n\r\n");
    if (!bodyp) { printf("bad response:\n%.400s\n", resp); return 1; }
    bodyp += 4;
    if (rq.status == 200) {
        print_answer(bodyp);
        printf("AI-OK\n");
    } else {
        /* 401/400 之类：把错误体打出来，骨架期就当验收——
           请求格式对不对，服务器的错误信息会告诉我们 */
        printf("[ai] non-200, body:\n%.600s\n", bodyp);
        printf("AI-ERR\n");
    }
    return 0;
}
