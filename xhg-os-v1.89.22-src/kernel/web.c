/* ============================================================
 * MiniOS v1.11 — web 命令：HTTP 客户端 + 文本模式渲染
 * 流程：域名 → DNS 换 IP → TCP 连 80 端口 → 发 GET 请求 →
 * 收响应 → 挖掉 script/style/注释和标签 → 剩下正文打印出来。
 * 就是个「文字版浏览器」：图没有，字都在。
 * v1.11：https 网站给友好提示；<a href> 链接收进表里，
 * 正文里标 [n]，web <n> 直接跳；web . 用缓存重看上一页。
 * ============================================================ */
#include "kernel.h"

extern int net_card_found;   /* pci.c：找到网卡了吗（net.c 同款） */

/* v1.35：72KB——MFS 单文件上限约 70KB，加上响应头刚好装下，
 * 旧版 32KB 装不下的部分只计数不存盘，落盘后半段是越界读的脏数据。
 * 缓冲搬进内核堆（kmalloc），内核 BSS 塞不下这么大的静态数组 */
#define WEB_BUF 73728
#define PAGE_CACHE_BUF 32768
static u8 *resp = 0;            /* 整个 HTTP 响应先攒这（首次用时从堆里领） */
static u8 page_cache[PAGE_CACHE_BUF];  /* v1.11：上一页正文缓存（web . 重看） */
static u32 page_cache_len = 0;

/* 领响应缓冲。0 = 堆也空了（基本不可能，72KB 而已） */
static u8 *resp_buf(void) {
    if (!resp) resp = (u8 *)kmalloc(WEB_BUF);
    return resp;
}

/* v1.11：链接表——渲染时收 <a href>，web <n> 跳转用 */
#define WEB_LINKS 16
#define WEB_LINK_LEN 96
static char links[WEB_LINKS][WEB_LINK_LEN];
static int nlinks = 0;
static char last_host[100] = "";   /* 相对链接补 host 用 */

static int str_len(const char *s) {
    int n = 0;
    while (s[n]) n++;
    return n;
}

static int streq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

/* 忽略大小写比较前 n 个字节 */
static int ci_eq(const char *a, const char *b, int n) {
    for (int i = 0; i < n; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return 1;
}

/* 把 "http://host[:port]/path" 或 "host[:port]/path" 拆开：
 * host 补 0（端口一并剥掉），path 指向斜杠后，*port_out 得端口（默认 80）。
 * v1.39：[IPv6地址] 里本身就有冒号，先找 ] 再看后面有没有 :port；
 * host 保留方括号（RFC 3986：Host 头里 v6 地址就该带 []） */
static void split_url(char *url, char **host, const char **path, int *port_out) {
    if (ci_eq(url, "http://", 7)) *host = url + 7;
    else *host = url;
    char *p = *host;
    *port_out = 80;                              /* 默认端口 */
    if (*p == '[') {
        while (*p && *p != ']') p++;
        if (*p == ']') p++;
        if (*p == ':') {                         /* ]:port → 剥端口 */
            int v = 0;
            for (char *r = p + 1; *r >= '0' && *r <= '9'; r++)
                v = v * 10 + (*r - '0');
            if (v > 0 && v <= 65535) *port_out = v;
            *p = 0;
            p++;
        }
        if (*p) { *path = p + 1; *p = 0; }
        else *path = "";
        return;
    }
    while (*p && *p != '/') p++;
    if (*p) { *path = p + 1; *p = 0; }
    else *path = "";
    for (char *q = *host; *q; q++)
        if (*q == ':') {                         /* host:port → 剥端口 */
            int v = 0;
            for (char *r = q + 1; *r >= '0' && *r <= '9'; r++)
                v = v * 10 + (*r - '0');
            if (v > 0 && v <= 65535) *port_out = v;
            *q = 0;
            break;
        }
}

/* 往请求缓冲里抄一段字 */
static void put(char *b, int *o, const char *s) {
    while (*s) b[(*o)++] = *s++;
}

/* chunked 解码：把「十六进制长度\r\n数据\r\n…0\r\n」拼回连续正文（原地压缩） */
static u32 dechunk(u8 *b, u32 len) {
    u32 o = 0, i = 0;
    while (i < len) {
        u32 sz = 0;
        int any = 0;
        while (i < len && b[i] != 13) {          /* 读一行十六进制长度 */
            u8 c = b[i++];
            u8 v = (c <= '9') ? (u8)(c - '0') : (u8)((c | 32) - 'a' + 10);
            if (v < 16) { sz = sz * 16 + v; any = 1; }
        }
        if (!any) break;
        i += 2;                                  /* 跳过 \r\n */
        if (sz == 0) break;                      /* 0 = 最后一小块 */
        if (i + sz > len) break;
        for (u32 k = 0; k < sz; k++) b[o++] = b[i + k];
        i += sz;
        while (i < len && b[i] != 13) i++;       /* 跳过块尾 \r\n */
        i += 2;
    }
    return o;
}

/* ---- 渲染：挖标签，留正文 ----
 * <script>/<style>/<!-- --> 整段扔掉；块级标签换成换行；
 * 实体（&amp; &lt; &gt;…）翻回原字；连续空白压成一个空格。 */
static const char *blocks[] = {
    "p", "div", "br", "li", "tr", "td", "th", "h1", "h2", "h3", "h4", "h5",
    "h6", "ul", "ol", "table", "header", "footer", "section", "article",
    "form", "title", 0
};

static void render(const u8 *b, u32 len) {
    char line[256];               /* 凑一行打一行 */
    int ln = 0;
    int last_space = 1;           /* 行首当空格算，压掉开头空白 */
    int in_title = 0;
    char title[64];
    int tn = 0;

    for (u32 i = 0; i < len; i++) {
        char c = (char)b[i];
        if (c != '<') {
            if (in_title) {                       /* 抓 <title> 里的字 */
                if (tn < 63) title[tn++] = c;
                continue;
            }
            if (c == '&') {                       /* 实体翻原字 */
                const char *e[] = {"amp;", "lt;", "gt;", "quot;", "apos;",
                                   "nbsp;", "#39;", 0};
                const char *r[] = {"&", "<", ">", "\"", "'", " ", "'", 0};
                int hit = -1;
                for (int k = 0; e[k]; k++) {
                    int m = str_len(e[k]);
                    if (i + m < len && ci_eq((const char *)b + i + 1, e[k], m)) {
                        hit = k;
                        i += m;
                        break;
                    }
                }
                if (hit >= 0) c = r[hit][0];
                else c = '&';                     /* 认不出的 & 原样留 */
                if (c == ' ' || c == '\n') {
                    if (!last_space) { line[ln++] = ' '; last_space = 1; }
                    continue;
                }
                line[ln++] = c;
                last_space = 0;
                if (ln >= 250) { line[ln] = 0; printf("%s", line); ln = 0; }
                continue;
            }
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                if (!last_space) { line[ln++] = ' '; last_space = 1; }
                if (ln >= 250) { line[ln] = 0; printf("%s", line); ln = 0; }
                continue;
            }
            line[ln++] = c;
            last_space = 0;
            if (ln >= 250) { line[ln] = 0; printf("%s", line); ln = 0; }
            continue;
        }

        /* ---- 标签 ---- */
        if (i + 3 < len && b[i+1] == '!' && b[i+2] == '-' && b[i+3] == '-') {
            i += 3;
            while (i + 2 < len && !(b[i] == '-' && b[i+1] == '-' && b[i+2] == '>'))
                i++;
            i += 2;
            continue;
        }
        u32 j = i + 1;
        int closing = 0;
        if (j < len && b[j] == '/') { closing = 1; j++; }
        char name[16];
        int nn = 0;
        while (j < len && ((b[j] >= 'a' && b[j] <= 'z') ||
                           (b[j] >= 'A' && b[j] <= 'Z') ||
                           (b[j] >= '0' && b[j] <= '9')) && nn < 15)
            name[nn++] = (char)(b[j++] | 32);
        name[nn] = 0;
        /* v1.11：<a href="..."> 收进链接表，正文里标 [n] */
        if (name[0] == 'a' && name[1] == 0 && !closing &&
            nlinks < WEB_LINKS) {
            /* 在标签里找 href=，抄下地址 */
            u32 q = j;
            char href[WEB_LINK_LEN];
            int hn = 0, got = 0;
            while (q < len && b[q] != '>') {
                if (!got && (b[q] | 32) == 'h' && q + 5 < len &&
 ci_eq((const char *)b + q, "href", 4)) {
                    q += 4;
                    while (q < len && (b[q] == ' ' || b[q] == '=')) q++;
                    if (q < len && (b[q] == '"' || b[q] == '\'')) {
                        u8 qc = b[q]; q++;
                        while (q < len && b[q] != qc && hn < WEB_LINK_LEN - 1)
                            href[hn++] = (char)b[q++];
                    } else {
                        while (q < len && b[q] != ' ' && b[q] != '>' &&
                               hn < WEB_LINK_LEN - 1)
                            href[hn++] = (char)b[q++];
                    }
                    got = 1;
                    continue;
                }
                if (b[q] == '"') { q++; while (q < len && b[q] != '"') q++; }
                q++;
            }
            if (got && hn) {
                href[hn] = 0;
                /* 相对地址补上当前网站的域名 */
                char full[WEB_LINK_LEN];
                int fn = 0;
                if (href[0] == '/') {
                    for (int t = 0; last_host[t] && fn < WEB_LINK_LEN - 1; t++)
                        full[fn++] = last_host[t];
                }
                for (int t = 0; href[t] && fn < WEB_LINK_LEN - 1; t++)
                    full[fn++] = href[t];
                full[fn] = 0;
                for (int t = 0; full[t]; t++) links[nlinks][t] = full[t];
                links[nlinks][fn] = 0;
                nlinks++;
                if (ln) { line[ln] = 0; printf("%s", line); ln = 0; }
                printf("[%d]", nlinks);
                last_space = 0;
            }
        }
        /* 跳到标签结束 */
        while (j < len && b[j] != '>') {
            if (b[j] == '"') { j++; while (j < len && b[j] != '"') j++; }
            j++;
        }
        i = j;                                    /* '>' 由外层 i++ 越过 */
        if (name[0] == 's' && name[1] == 'c' && name[2] == 'r' && !closing) {
            /* script：整段挖掉，直到 </script> */
            const u8 *end = b + len;
            for (const u8 *q = b + i + 1; q + 9 <= end; q++)
                if (ci_eq((const char *)q, "</script", 8)) {
                    i = (u32)(q - b) + 8;
                    while (i < len && b[i] != '>') i++;
                    break;
                }
            continue;
        }
        if (name[0] == 's' && name[1] == 't' && name[2] == 'y' && !closing) {
            /* style：同样整段挖掉 */
            const u8 *end = b + len;
            for (const u8 *q = b + i + 1; q + 7 <= end; q++)
                if (ci_eq((const char *)q, "</style", 7)) {
                    i = (u32)(q - b) + 7;
                    while (i < len && b[i] != '>') i++;
                    break;
                }
            continue;
        }
        if (name[0] == 't' && name[1] == 'i' && name[2] == 't') {
            if (closing && in_title) {            /* </title>：报名字 */
                title[tn] = 0;
                console_set_color(0x0E);
                printf("web: %s\n", title);
                console_set_color(0x0F);
                in_title = 0;
            } else if (!closing) in_title = 1;
            continue;
        }
        /* 块级标签：换行 */
        for (int k = 0; blocks[k]; k++) {
            if (streq(name, blocks[k])) {
                if (ln) { line[ln] = 0; printf("%s\n", line); ln = 0; }
                else if (!last_space) printf("\n");
                last_space = 1;
                break;
            }
        }
    }
    if (ln) { line[ln] = 0; printf("%s\n", line); }
}

/* ---- web 命令主体 ---- */
void net_web(const char *url) {
    if (!net_card_found) { printf("web: no network card\n"); return; }
    if (!url || !url[0]) { printf("usage: web <url>\n"); return; }

    /* v1.49：https:// 前缀剥掉，走内核 TLS 1.3 加密抓取（tls13_http） */
    int is_https = 0;
    if (ci_eq(url, "https://", 8)) { is_https = 1; url += 8; }
    else if (ci_eq(url, "https:", 6)) { is_https = 1; url += 6; }
    if (is_https && !url[0]) { printf("web: https needs a host\n"); return; }

    /* v1.11：web . 用缓存重看上一页，不联网 */
    if (url[0] == '.' && !url[1]) {
        if (!page_cache_len) { printf("web: no page cached yet\n"); return; }
        printf("web: (cached page, %d bytes)\n", (int)page_cache_len);
        render(page_cache, page_cache_len);
        printf("\nweb: done\n");
        return;
    }

    /* v1.11：web <n> 跳到上一页的第 n 个链接 */
    int all_digit = 1;
    for (const char *p = url; *p; p++)
        if (*p < '0' || *p > '9') { all_digit = 0; break; }
    if (all_digit) {
        int n = 0;
        for (const char *p = url; *p; p++) n = n * 10 + (*p - '0');
        if (n < 1 || n > nlinks || !links[n - 1][0]) {
            printf("web: no link #%d (last page had %d)\n", n, nlinks);
            return;
        }
        printf("web: -> %s\n", links[n - 1]);
        net_web(links[n - 1]);
        return;
    }

    if (!resp_buf()) { printf("web: out of memory\n"); return; }

    char host[100];
    int n = 0;
    while (url[n] && n < 99) { host[n] = url[n]; n++; }
    host[n] = 0;
    char *h;
    const char *path;
    int port;
    split_url(host, &h, &path, &port);
    /* v1.49：https 默认端口 443（split_url 不认协议，只给 80） */
    if (is_https && port == 80) port = 443;

    u32 total = 0;                               /* 两条路径共用：收到的总字节数 */

    /* v1.39：[v6字面地址] 不要求先有 IPv4 地址（v6 源地址 tcp_connect6 自己领） */
    if (h[0] != '[' && !net_my_ip()) {
        printf("web: no IP yet, run 'dhcp' first\n");
        return;
    }

    printf("web: looking up %s...\n", h);
    /* v1.39：[v6字面地址] → 抽出括号里的地址，走 tcp_connect6 直连 */
    if (h[0] == '[') {
        if (is_https) {                          /* v1.49：tls13_http 只走 IPv4 */
            printf("web: https over IPv6 literal not supported yet\n");
            return;
        }
        char a[80];
        int an = 0;
        for (const char *p = h + 1; *p && *p != ']'; p++)
            if (an < 79) a[an++] = *p;
        a[an] = 0;
        u8 ip6[16];
        if (net_parse_ip6(a, ip6)) {
            printf("web: bad IPv6 '%s'\n", a);
            return;
        }
        printf("web: connecting [%s]:%d over IPv6...\n", a, port);
        int rc = tcp_connect6(ip6, (u16)port);
        if (rc) { printf("web: connect6 failed (%d)\n", rc); return; }
        goto connected;
    }
    /* v1.49：https → tls13_http 一步到位（DNS + TLS 1.3 握手 + GET + 收完整响应），
     * 响应落进同一个 resp 缓冲，落进下面共享的后处理 */
    if (is_https) {
        char req[512];
        int rn = 0;
        put(req, &rn, "GET /");
        put(req, &rn, path);
        put(req, &rn, " HTTP/1.1\r\nHost: ");
        put(req, &rn, h);
        put(req, &rn, "\r\nUser-Agent: XHG-OS/1.64\r\nConnection: close\r\n\r\n");
        printf("web: TLS 1.3 connecting %s:%d...\n", h, port);
        int xstatus = 0;
        int rc = tls13_http(h, (u16)port, req, (u32)rn,
                            resp, WEB_BUF, &total, &xstatus);
        if (rc) { printf("web: TLS failed (code %d)\n", rc); return; }
        if (!total) { printf("web: no response\n"); return; }
        goto have_resp;
    }

    /* v1.35：全是数字和点 → 当 IP 直连，不劳驾 DNS */
    u32 ip = 0;
    if (net_parse_ip(h, &ip) == 0) {
        printf("web: %s is a plain IP, skipping DNS\n", h);
    } else {
        if (net_dns(h)) { printf("web: DNS failed for %s\n", h); return; }
        ip = net_dns_ip();
        if (!ip) { printf("web: DNS gave no address\n"); return; }
    }

    printf("web: connecting %d.%d.%d.%d:%d...\n",
           ip >> 24, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF, port);
    if (tcp_connect(ip, port)) { printf("web: connect failed\n"); return; }

connected:

    /* 拼 GET 请求：Connection: close 让服务器发完就挂断，好判断收完了 */
    char req[512];
    int rn = 0;
    put(req, &rn, "GET /");
    put(req, &rn, path);
    put(req, &rn, " HTTP/1.1\r\nHost: ");
    put(req, &rn, h);
    put(req, &rn, "\r\nUser-Agent: XHG-OS/1.49\r\nConnection: close\r\n\r\n");
    if (tcp_send((const u8 *)req, (u32)rn)) {
        printf("web: send failed\n");
        tcp_close();
        return;
    }

    /* 收响应，直到对方挂断或超时（v1.35：连续 3 次超时才认输，
     * 给丢包重传留时间） */
    int timedout = 0;
    int quiet = 0;
    for (;;) {
        u8 chunk[2048];
        int r = tcp_recv(chunk, sizeof(chunk), 500);   /* 5 秒没动静记一次 */
        if (r > 0) {
            if (total + (u32)r <= WEB_BUF)
                for (int k = 0; k < r; k++) resp[total + k] = chunk[k];
            total += (u32)r;                           /* 超大的页面扔尾巴 */
            quiet = 0;
        } else if (r == 0) break;                      /* 对方挂了 */
        else if (++quiet >= 3) { timedout = 1; break; }
    }
    tcp_close();
    if (!total) { printf("web: no response (timeout)\n"); return; }
    if (timedout) printf("web: timed out, showing what arrived (%d B)\n", (int)total);

have_resp:
    /* 状态行 */
    if (total < 12 || !ci_eq((const char *)resp, "HTTP/", 5)) {
        printf("web: not HTTP (%d bytes)\n", (int)total);
        for (u32 i = 0; i < total && i < 48; i++) {
            printf("%x ", resp[i]);
            if ((i & 15) == 15) printf("\n");
        }
        printf("\n");
        return;
    }
    int status = (resp[9] - '0') * 100 + (resp[10] - '0') * 10 + (resp[11] - '0');

    /* 找头部结束（空行），头部里顺手看是不是 chunked */
    u32 body = 0;
    for (u32 i = 0; i + 3 < total; i++)
        if (resp[i] == 13 && resp[i+1] == 10 && resp[i+2] == 13 && resp[i+3] == 10) {
            body = i + 4;
            break;
        }
    if (!body) { printf("web: bad response\n"); return; }

    int chunked = 0;
    for (u32 i = 0; i + 7 < body; i++)
        if (ci_eq((const char *)resp + i, "chunked", 7)) { chunked = 1; break; }

    printf("web: HTTP status %d, %d bytes\n", status, (int)total);
    if (status != 200 && status != 0) {
        /* 3xx/4xx/5xx：正文也打出来（错误页也是页） */
    }
    u32 blen = total - body;
    if (chunked) blen = dechunk(resp + body, blen);
    /* v1.11：记住域名（相对链接用）、存缓存、清链接表，然后渲染 */
    {
        int t = 0;
        for (; h[t] && t < 99; t++) last_host[t] = h[t];
        last_host[t] = 0;
    }
    nlinks = 0;
    if (blen > PAGE_CACHE_BUF) blen = PAGE_CACHE_BUF;   /* 缓存只装得下这么多 */
    for (u32 t = 0; t < blen; t++) page_cache[t] = resp[body + t];
    page_cache_len = blen;
    render(resp + body, blen);
    printf("\nweb: done (%d links, 'web <n>' to jump, 'web .' to re-read)\n",
           nlinks);
}

/* ============================================================
 * v1.50 — https 流式落盘（wget / https 存盘共用）
 * 正文边收边写 MFS（tls13 sink 钩子），resp 只留头部——
 * MFS 双间接扩容后单文件上限 3MB，64KB 缓冲不再是天花板。
 * 返回 0 = 成功（*body_len 正文字节数，*status HTTP 状态码）；
 * 1 = HTTP 非 200（文件已删）；<0 = TLS/写盘失败（取负即错误码）。
 * ============================================================ */
struct http_save_ctx { int ino; u32 off; int failed; };
static int http_save_sink(void *ctx, const u8 *data, u32 len) {
    struct http_save_ctx *s = (struct http_save_ctx *)ctx;
    if (mfs_vwrite(s->ino, s->off, data, len) < 0) { s->failed = 1; return -1; }
    s->off += len;
    return 0;
}

int web_https_save(const char *host, u16 port, const char *req, u32 reqlen,
                   const char *file, u32 *body_len, int *status) {
    char wpath[130];
    if (file[0] == '/') {
        int wi = 0;
        while (file[wi] && wi < 125) { wpath[wi] = file[wi]; wi++; }
        wpath[wi] = 0;
    } else {
        wpath[0] = '/';
        int wi = 0;
        while (file[wi] && wi < 120) { wpath[1 + wi] = file[wi]; wi++; }
        wpath[1 + wi] = 0;
    }
    mfs_rm(wpath);                       /* 覆盖语义：旧文件先删（没有不报错） */
    int ino = mfs_vfs_create(wpath);
    if (ino < 0) return -1;
    u8 *hresp = (u8 *)kmalloc(65536);    /* 只为头部 + 状态行解析 */
    if (!hresp) { mfs_rm(wpath); return -1; }
    struct http_save_ctx s;
    s.ino = ino; s.off = 0; s.failed = 0;
    u32 total = 0;
    int st = 0;
    tls13_set_sink(http_save_sink, &s);
    int rc = tls13_http(host, (u16)port, req, reqlen,
                        hresp, 65536, &total, &st);
    tls13_set_sink(0, 0);                /* 摘钩子，别污染后面的连接 */
    kfree(hresp);
    if (rc) { mfs_rm(wpath); return -rc; }
    if (s.failed) { mfs_rm(wpath); return -1; }
    if (st != 200) { mfs_rm(wpath); *status = st; return 1; }
    if (total < 12 || s.off == 0) { mfs_rm(wpath); return -1; }
    *body_len = s.off;
    *status = st;
    return 0;
}

/* ============================================================
 * v1.24 — wget：HTTP GET 下载，文件存进 MFS
 * 复用 web 的 URL 拆分和 TCP 流程，但正文不渲染，
 * 原样落盘。支持数字 IP 直连（10.0.2.2 这类，不用 DNS）。
 * ============================================================ */
void net_wget(const char *url, const char *file) {
    if (!net_card_found) { printf("wget: no network card\n"); return; }
    if (!url || !url[0] || !file || !file[0]) {
        printf("usage: wget <url> <file>\n"); return;
    }
    /* v1.49：https:// 前缀剥掉，走内核 TLS 1.3 加密下载（tls13_http） */
    int is_https = 0;
    if (ci_eq(url, "https://", 8)) { is_https = 1; url += 8; }
    else if (ci_eq(url, "https:", 6)) { is_https = 1; url += 6; }
    if (is_https && !url[0]) { printf("wget: https needs a host\n"); return; }
    if (!resp_buf()) { printf("wget: out of memory\n"); return; }

    char host[100];
    int n = 0;
    while (url[n] && n < 99) { host[n] = url[n]; n++; }
    host[n] = 0;
    char *h;
    const char *path;
    int port;
    split_url(host, &h, &path, &port);
    /* v1.49：https 默认端口 443 */
    if (is_https && port == 80) port = 443;

    u32 total = 0;                               /* 两条路径共用：收到的总字节数 */

    /* v1.39：[v6字面地址] 不要求先有 IPv4 地址 */
    if (h[0] != '[' && !net_my_ip()) {
        printf("wget: no IP yet, run 'dhcp' first\n");
        return;
    }

    /* v1.39：[v6字面地址] → 走 tcp_connect6（wget 的 ip_lit 判断认不得方括号，
     * 得赶在它前面分流） */
    if (h[0] == '[') {
        if (is_https) {                          /* v1.49：tls13_http 只走 IPv4 */
            printf("wget: https over IPv6 literal not supported yet\n");
            return;
        }
        char a[80];
        int an = 0;
        for (const char *p = h + 1; *p && *p != ']'; p++)
            if (an < 79) a[an++] = *p;
        a[an] = 0;
        u8 ip6[16];
        if (net_parse_ip6(a, ip6)) {
            printf("wget: bad IPv6 '%s'\n", a);
            return;
        }
        printf("wget: connecting [%s]:%d over IPv6...\n", a, port);
        int rc = tcp_connect6(ip6, (u16)port);
        if (rc) { printf("wget: connect6 failed (%d)\n", rc); return; }
        goto connected;
    }

    /* v1.50：https → 流式落盘，正文边收边写 MFS（上限 3MB） */
    if (is_https) {
        char req[512];
        int rn = 0;
        put(req, &rn, "GET /");
        put(req, &rn, path);
        put(req, &rn, " HTTP/1.1\r\nHost: ");
        put(req, &rn, h);
        put(req, &rn, "\r\nUser-Agent: XHG-OS/1.64 wget\r\nConnection: close\r\n\r\n");
        printf("wget: TLS 1.3 connecting %s:%d...\n", h, port);
        u32 blen = 0;
        int xstatus = 0;
        int rc = web_https_save(h, (u16)port, req, (u32)rn,
                                file, &blen, &xstatus);
        if (rc == 1) {
            printf("wget: HTTP status %d (expected 200)\n", xstatus);
            return;
        }
        if (rc == 7) { printf("wget: DNS failed, run 'dhcp' first?\n"); return; }
        if (rc) { printf("wget: TLS/save failed (%d)\n", rc); return; }
        printf("wget: saved %d bytes -> %s\n", (int)blen, file);
        return;
    }

    /* 全是数字和点 → 当 IP 直连，不走 DNS */
    u32 ip = 0;
    int ip_lit = 1;
    for (const char *p = h; *p; p++)
        if ((*p < '0' || *p > '9') && *p != '.') { ip_lit = 0; break; }
    if (ip_lit) {
        u32 v[4]; int vi = 0; u32 cur = 0; int ok = 1;
        for (const char *p = h; ; p++) {
            if (*p == '.' || *p == 0) {
                if (vi >= 4 || p == h || cur > 255) { ok = 0; break; }
                v[vi++] = cur; cur = 0;
                if (!*p) break;
            } else if (*p >= '0' && *p <= '9') {
                cur = cur * 10 + (u32)(*p - '0');
            } else { ok = 0; break; }
        }
        if (ok && vi == 4)
            ip = (v[0] << 24) | (v[1] << 16) | (v[2] << 8) | v[3];
        else { printf("wget: bad IP '%s'\n", h); return; }
    } else {
        printf("wget: looking up %s...\n", h);
        if (net_dns(h)) { printf("wget: DNS failed for %s\n", h); return; }
        ip = net_dns_ip();
        if (!ip) { printf("wget: DNS gave no address\n"); return; }
    }

    printf("wget: connecting %d.%d.%d.%d:%d...\n",
           ip >> 24, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF, port);
    if (tcp_connect(ip, port)) { printf("wget: connect failed\n"); return; }

connected:

    char req[512];
    int rn = 0;
    put(req, &rn, "GET /");
    put(req, &rn, path);
    put(req, &rn, " HTTP/1.1\r\nHost: ");
    put(req, &rn, h);
    put(req, &rn, "\r\nUser-Agent: XHG-OS/1.49 wget\r\nConnection: close\r\n\r\n");
    if (tcp_send((const u8 *)req, (u32)rn)) {
        printf("wget: send failed\n");
        tcp_close();
        return;
    }

    /* 收响应直到对方挂断或超时（tcp_recv 内部一直在泵收包）。
     * v1.35：偶尔一次超时别急着收摊——丢包重传期间对方可能
     * 好几秒没动静，连续 3 次超时（15 秒）才认输 */
    int quiet = 0;
    for (;;) {
        u8 chunk[2048];
        int r = tcp_recv(chunk, sizeof(chunk), 500);
        if (r > 0) {
            if (total + (u32)r <= WEB_BUF)
                for (int k = 0; k < r; k++) resp[total + k] = chunk[k];
            total += (u32)r;
            quiet = 0;
        } else if (r == 0) break;        /* 0 = 挂断 */
        else if (++quiet >= 3) break;    /* -1 = 连续 15 秒没动静 */
    }
    tcp_close();
    if (!total) { printf("wget: no response (timeout)\n"); return; }

have_resp:
    if (total < 12 || !ci_eq((const char *)resp, "HTTP/", 5)) {
        printf("wget: not HTTP (%d bytes)\n", (int)total);
        return;
    }
    int status = (resp[9] - '0') * 100 + (resp[10] - '0') * 10 + (resp[11] - '0');

    /* 找头部结束（空行） */
    u32 body = 0;
    for (u32 i = 0; i + 3 < total; i++)
        if (resp[i] == 13 && resp[i+1] == 10 && resp[i+2] == 13 && resp[i+3] == 10) {
            body = i + 4;
            break;
        }
    if (!body) { printf("wget: bad response\n"); return; }

    /* 头里找 Content-Length（python http.server 会给） */
    u32 clen = 0;
    for (u32 i = 0; i + 15 < body; i++)
        if (ci_eq((const char *)resp + i, "content-length:", 15)) {
            i += 15;
            while (i < body && (resp[i] == ' ' || resp[i] == ':')) i++;
            u32 d = 0;
            while (i < body && resp[i] >= '0' && resp[i] <= '9') {
                d = d * 10 + (u32)(resp[i] - '0');
                i++;
            }
            clen = d;
            break;
        }

    if (status != 200) {
        printf("wget: HTTP status %d (expected 200)\n", status);
        return;
    }
    u32 blen = total - body;
    if (clen && blen > clen) blen = clen;    /* 别把尾部的杂音存进去 */
    if (!blen) { printf("wget: empty body\n"); return; }
    if (blen > WEB_BUF) {
        /* v1.50：明文路径受 72KB 缓冲限制；大文件走 https URL，
         * 那条路是流式落盘，上限 3MB */
        printf("wget: file too big for plaintext wget (~70KB); "
               "use https:// URL for streaming (3MB)\n");
        return;
    }

    char wpath[130];
    if (file[0] == '/') { int wi=0; while (file[wi] && wi<125) { wpath[wi]=file[wi]; wi++; } wpath[wi]=0; }
    else { wpath[0]='/'; int wi=0; while (file[wi] && wi<120) { wpath[1+wi]=file[wi]; wi++; } wpath[1+wi]=0; }
    int wr = mfs_write_file(wpath, resp + body, blen);
    if (wr != 0) {
        printf("wget: save to %s failed (code %d)\n", file, wr);
        return;
    }
    printf("wget: saved %d bytes -> %s\n", (int)blen, file);
}

/* ============================================================
 * v1.35 — httpd：MiniOS 自己当网站服务器
 * tcp_listen 守 80 端口，客人（浏览器/curl）敲门就接，
 * 读到请求头结束（空行）就回一张迷你主页，挂断接着等下一位。
 * 按 ESC 打烊。服务器模式靠 tcp.c 的 LISTEN 状态撑腰。
 * ============================================================ */
void net_httpd(void) {
    if (!net_card_found) { printf("httpd: no network card\n"); return; }
    /* v1.39：纯 v6 环境也能开门，IPv4 地址有就报，没有不拦 */
    if (net_my_ip())
        printf("httpd: serving on %d.%d.%d.%d:80 (press ESC to stop)\n",
               net_my_ip() >> 24, (net_my_ip() >> 16) & 0xFF,
               (net_my_ip() >> 8) & 0xFF, net_my_ip() & 0xFF);
    else
        printf("httpd: serving on port 80 (press ESC to stop)\n");
    /* v1.35.1：服务器要长跑，得把 shell 包住命令的调度封锁放开，
     * 不然心跳任务永远排不上队——v1.35 的「假死机」就是它：
     * 心跳不响了、打字没回显，内核其实活得好好的 */
    sched_hold(0);
    if (tcp_listen(80)) { printf("httpd: cannot listen\n"); return; }

    int hits = 0;
    for (;;) {
        if (kbd_getchar() == 27) break;          /* ESC 打烊 */
        if (tcp_accept(100)) continue;           /* 等 1 秒再看键盘 */

        /* 读请求：攒到空行（\r\n\r\n）或超时就当读完了 */
        static u8 req[1024];
        u32 rl = 0;
        int gotreq = 0;
        u32 deadline = sys_ticks + 300;
        while ((int)(deadline - sys_ticks) > 0) {
            int r = tcp_recv(req + rl, sizeof(req) - 1 - rl, 50);
            if (r > 0) {
                rl += (u32)r;
                req[rl] = 0;
                for (u32 i = 0; i + 3 < rl; i++)
                    if (req[i] == 13 && req[i+1] == 10 &&
                        req[i+2] == 13 && req[i+3] == 10) { gotreq = 1; break; }
                if (gotreq) break;
            } else if (r == 0) break;            /* 对方先挂了 */
        }
        req[rl] = 0;
        hits++;
        printf("httpd: request #%d, %d bytes\n", hits, (int)rl);

        /* 回一张迷你主页：Content-Length 算好，浏览器才知道正文多长 */
        char body[512];
        int bn = 0;
        put(body, &bn, "<html><head><title>XHG OS</title></head><body>");
        put(body, &bn, "<h1>Hello from XHG OS v1.42!</h1>");
        put(body, &bn, "<p>This page is served by my own TCP stack ");
        put(body, &bn, "(three-way handshake, ACK and retransmit, all from scratch).</p>");
        put(body, &bn, "<p>Requests served: ");
        char num[16];
        int hn = 0;
        if (hits == 0) num[hn++] = '0';
        for (int v = hits; v > 0; v /= 10) num[hn++] = (char)('0' + v % 10);
        for (int i = hn - 1; i >= 0; i--) body[bn++] = num[i];
        put(body, &bn, "</p></body></html>");

        char head[256];
        int hn2 = 0;
        put(head, &hn2, "HTTP/1.0 200 OK\r\nContent-Type: text/html\r\n");
        put(head, &hn2, "Connection: close\r\nContent-Length: ");
        char cl[16];
        int cn = 0;
        for (int v = bn; v > 0; v /= 10) cl[cn++] = (char)('0' + v % 10);
        if (bn == 0) cl[cn++] = '0';
        for (int i = cn - 1; i >= 0; i--) head[hn2++] = cl[i];
        put(head, &hn2, "\r\n\r\n");

        if (tcp_send((const u8 *)head, (u32)hn2) == 0)
            tcp_send((const u8 *)body, (u32)bn);
        tcp_close();                             /* 挂断，自动回 LISTEN 等下一位 */
    }
    tcp_stop();
    printf("httpd: stopped after %d requests\n", hits);
}

/* ============================================================
 * v1.53 — castd：投屏服务原型（uid 1000 专属，shell 里已拦）
 * 把屏幕缩成 240x135 的 RGB 帧：逻辑 960x540 每隔 4 个像素
 * 采一个。客人连上 9800 端口，发 g 给一帧，发 q 送客。
 * 帧格式：8 字节 "XHGCAST1" + 宽(u16) + 高(u16) + RGB888。
 * 帧缓冲走 kmalloc 不占 BSS——BSS 离 0xA0000 红线只剩几十 KB。
 * 按 ESC 打烊。真投屏（连续帧 + 压缩）留给下一版。
 * ============================================================ */
#define CAST_W 480
#define CAST_H 270
#define CAST_STEP 2                  /* 逻辑 960x540 每 2 像素采 1 个 */
#define CAST_HDR 12
void net_castd(void) {
    if (!net_card_found) { printf("cast: no network card\n"); return; }
    static u8 *frame;                /* 只分配一次，退出服务不还（下次进来接着用） */
    if (!frame) {
        frame = kmalloc(CAST_HDR + CAST_W * CAST_H * 3);
        if (!frame) { printf("cast: out of memory\n"); return; }
    }
    for (int i = 0; i < 8; i++) frame[i] = "XHGCAST1"[i];
    frame[8]  = CAST_W & 0xFF; frame[9]  = CAST_W >> 8;
    frame[10] = CAST_H & 0xFF; frame[11] = CAST_H >> 8;
    printf("cast: serving %dx%d on port 9800 (ESC to stop)\n", CAST_W, CAST_H);
    sched_hold(0);                   /* 同 httpd：长跑服务放开调度封锁 */
    if (tcp_listen(9800)) { printf("cast: cannot listen\n"); return; }

    int frames = 0, done = 0;
    while (!done) {
        if (kbd_getchar() == 27) break;          /* ESC 打烊 */
        if (tcp_accept(100)) continue;           /* 等 1 秒再看键盘 */

        u8 cmd;
        for (;;) {                               /* 服务一位客人，直到 q/挂断/ESC */
            if (kbd_getchar() == 27) { done = 1; break; }
            int r = tcp_recv(&cmd, 1, 100);
            if (r < 0) continue;                 /* 还没发话，接着等 */
            if (r == 0 || cmd == 'q') break;     /* 客人走了 */
            if (cmd != 'g') continue;
            u8 *px = frame + CAST_HDR;
            for (int y = 0; y < CAST_H; y++)
                for (int x = 0; x < CAST_W; x++) {
                    u32 c = gfx_readpixel(x * CAST_STEP, y * CAST_STEP);
                    *px++ = (u8)(c >> 16);       /* R */
                    *px++ = (u8)(c >> 8);        /* G */
                    *px++ = (u8)c;               /* B */
                }
            if (tcp_send(frame, CAST_HDR + CAST_W * CAST_H * 3)) {
                printf("cast: send failed\n");
                break;
            }
            frames++;
            printf("cast: frame #%d sent\n", frames);
        }
        if (!done) tcp_close();                  /* 送客，回 LISTEN 等下一位 */
    }
    tcp_stop();
    printf("cast: stopped after %d frames\n", frames);
}
