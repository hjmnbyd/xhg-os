/* localai.c — v1.56 端侧命令翻译模型（int8 定点推理，内核无浮点可跑）
 * 模型文件 /localai.bin 由训练端导出：exp/gelu 查表 + int8 权重 + Q16 定点 scale
 * 全程 Q12 定点（1.0 = 4096），softmax 的 exp 和 gelu 走表
 */
#include "kernel.h"

#define V   256
#define CTX 48
#define D   64
#define NH  4
#define NL  2
#define HD  (D/NH)          /* 16，开方正好是 4，整数移位搞定 */
#define D3  (3*D)
#define D4  (4*D)
#define Q12 4096
#define EXPN 1024           /* exp 表项数，覆盖 x∈[0,65536) Q12（真实 0~16），步长 64 Q12 */
#define GELUN 2048          /* gelu 表项数，覆盖 [-8,8) 真实值，步长 32 Q12 */

static i8  *wte, *wpe;                 /* int8 权重 */
static i32  sc_wte, sc_wpe;            /* Q16 scale */
static i16  lnfg[D], lnfb[D];          /* Q12 */
struct lparams {
    i16 ln1g[D], ln1b[D], ln2g[D], ln2b[D];   /* Q12 */
    i32 bqkv[D3], bo[D], b1[D4], b2[D];       /* Q12 */
    i8  wqkv[D*D3], wo[D*D], w1[D*D4], w2[D4*D];
    i32 sc_wqkv, sc_wo, sc_w1, sc_w2;
};
static struct lparams *LP[NL];
static i16 *exp_tab, *gelu_tab;
static int lai_ready = 0;

/* 前向缓冲（Q12）——kmalloc 一整块，指针切分 */
static i32 *xbuf, *h1, *qkv, *att, *ao, *h2, *m1, *m2, *xf, *probs;
#define X(l) (xbuf + (l)*CTX*D)

static int bufs_ready = 0;
static int alloc_bufs(void) {
    if (bufs_ready) return 0;
    xbuf = kmalloc((NL+1)*CTX*D*4); h1 = kmalloc(CTX*D*4);
    qkv = kmalloc(CTX*D3*4); att = kmalloc(CTX*D*4); ao = kmalloc(CTX*D*4);
    h2 = kmalloc(CTX*D*4); m1 = kmalloc(CTX*D4*4); m2 = kmalloc(CTX*D*4);
    xf = kmalloc(CTX*D*4); probs = kmalloc(NH*CTX*CTX*4);
    if (!xbuf||!h1||!qkv||!att||!ao||!h2||!m1||!m2||!xf||!probs) return -1;
    bufs_ready = 1;
    return 0;
}

static i32 q8_to_q12(i8 v, i32 sc) {           /* 权重 int8 -> Q12 */
    return ((i32)v * sc) >> 4;                 /* sc 是 Q16：v*sc>>16 是真实值，<<12 得 Q12 */
}
static i32 isqrt32(i32 v) {
    if (v <= 0) return 0;
    i32 s = 0;
    /* v1.56 修复：原实现 e 步长为 2，只试了偶数位，sqrt 结果差 ~2.5 倍；
     * 改为从 bit 15 到 0 逐位贪心（sqrt(2^31) < 2^16），除法写法防 t*t 溢出 */
    for (int e = 15; e >= 0; e--) {
        i32 t = s + (1 << e);
        if (t <= v / t) { s = t; }
    }
    return s;
}
static void ln_q12(i32 *y, const i32 *x, const i16 *g, const i16 *b, int rows) {
    for (int t = 0; t < rows; t++) {
        i32 mu = 0;
        u64 var = 0;    /* v1.56 修复：e*e 累加可达 2^36，i32 会溢出变负 */
        for (int d = 0; d < D; d++) mu += x[t*D+d];
        mu /= D;
        for (int d = 0; d < D; d++) { i32 e = x[t*D+d]-mu; var += (u64)((i32)e*e); }
        var /= D;
        i32 std = (var > 2147483647ULL) ? 46340 : isqrt32((i32)var);
        if (std == 0) std = 1;
        for (int d = 0; d < D; d++) {
            i32 xh = (x[t*D+d]-mu) * Q12 / std;      /* xhat Q12 */
            y[t*D+d] = (i32)(((i64)xh * g[d]) >> 12) + b[d];
        }
    }
}
/* 单次前向：win 是最近 CTX 字节；out 是最后位置的 Q12 logits（V 项） */
static void forward_last(i32 *out, const unsigned char *win) {
    for (int t = 0; t < CTX; t++)
        for (int d = 0; d < D; d++)
            X(0)[t*D+d] = q8_to_q12(wte[win[t]*D+d], sc_wte)
                        + q8_to_q12(wpe[t*D+d], sc_wpe);
    for (int l = 0; l < NL; l++) {
        struct lparams *P = LP[l];
        ln_q12(h1, X(l), P->ln1g, P->ln1b, CTX);
        for (int t = 0; t < CTX; t++)
            for (int d = 0; d < D3; d++) {
                i32 acc = 0;
                for (int i = 0; i < D; i++) acc += (i32)P->wqkv[i*D3+d] * h1[t*D+i];
                qkv[t*D3+d] = (i32)(((i64)acc * P->sc_wqkv) >> 16) + P->bqkv[d];
            }
        for (int h = 0; h < NH; h++) {
            i32 *Pr = probs + h*CTX*CTX;
            for (int t = 0; t < CTX; t++) {
                const i32 *Q = qkv+t*D3+h*HD;
                i32 mx = -1 << 30, sum = 0;
                for (int t2 = 0; t2 <= t; t2++) {
                    const i32 *K = qkv+t2*D3+D+h*HD;
                    i64 s64 = 0;
                    for (int d = 0; d < HD; d++) s64 += (i64)Q[d]*K[d];
                    i32 s = (i32)(s64 >> 14);   /* Q24 -> Q12，含 /sqrt(HD)=4；v1.56 修复：点积累加用 64 位 */
                    Pr[t2*CTX+t] = s;
                    if (s > mx) mx = s;
                }
                for (int t2 = 0; t2 <= t; t2++) {
                    i32 e = mx - Pr[t2*CTX+t];      /* >=0, Q12；v1.56 修复：原写法 e<=0 被清零，注意力退化成均匀权重 */
                    int idx = e >> 6;               /* 步长 1/64 */
                    if (idx < 0) idx = 0;           /* 防御：e 理论上非负 */
                    if (idx >= EXPN) idx = EXPN-1;
                    Pr[t2*CTX+t] = exp_tab[idx];
                    sum += exp_tab[idx];
                }
                if (sum == 0) {
                    printf("local: sum=0 t=%d mx=%d exp0=%d %d %d\n",
                           t, mx, exp_tab[0], exp_tab[1], exp_tab[2]);
                    return -1;
                }
                for (int t2 = 0; t2 <= t; t2++)
                    Pr[t2*CTX+t] = Pr[t2*CTX+t] * Q12 / sum;
                i32 *outp = att+t*D+h*HD;
                for (int d = 0; d < HD; d++) outp[d] = 0;
                for (int t2 = 0; t2 <= t; t2++) {
                    i32 p = Pr[t2*CTX+t];
                    const i32 *Vv = qkv+t2*D3+2*D+h*HD;
                    for (int d = 0; d < HD; d++) outp[d] += p * Vv[d] >> 12;
                }
            }
        }
        for (int t = 0; t < CTX; t++)
            for (int d = 0; d < D; d++) {
                i32 acc = 0;
                for (int i = 0; i < D; i++) acc += (i32)P->wo[i*D+d] * att[t*D+i];
                ao[t*D+d] = (i32)(((i64)acc * P->sc_wo) >> 16) + P->bo[d];
                X(l+1)[t*D+d] = X(l)[t*D+d] + ao[t*D+d];
            }
        ln_q12(h2, X(l+1), P->ln2g, P->ln2b, CTX);
        for (int t = 0; t < CTX; t++)
            for (int d = 0; d < D4; d++) {
                i32 acc = 0;
                for (int i = 0; i < D; i++) acc += (i32)P->w1[i*D4+d] * h2[t*D+i];
                m1[t*D4+d] = (i32)(((i64)acc * P->sc_w1) >> 16) + P->b1[d];
                int gi = (m1[t*D4+d] + 32768) >> 5;   /* [-8,8) 真实值，步长 32 Q12 */
                if (gi < 0) gi = 0; if (gi >= GELUN) gi = GELUN-1;
                m1[t*D4+d] = gelu_tab[gi];
            }
        for (int t = 0; t < CTX; t++)
            for (int d = 0; d < D; d++) {
                i32 acc = 0;
                for (int i = 0; i < D4; i++) acc += (i32)P->w2[i*D+d] * m1[t*D4+i];
                m2[t*D+d] = (i32)(((i64)acc * P->sc_w2) >> 16) + P->b2[d];
                X(l+1)[t*D+d] += m2[t*D+d];
            }
    }
    ln_q12(xf, X(NL), lnfg, lnfb, CTX);
    int t = CTX-1;
    for (int v = 0; v < V; v++) {
        i32 acc = 0;
        for (int d = 0; d < D; d++) acc += (i32)wte[v*D+d] * xf[t*D+d];
        out[v] = (i32)(((i64)acc * sc_wte) >> 16);
    }
}

int localai_load(void) {
    /* v1.56 修复：LP/exp_tab/gelu_tab 此前从未分配（空指针写只读页 → PAGE FAULT） */
    if (!exp_tab) exp_tab = kmalloc(EXPN*2);
    if (!gelu_tab) gelu_tab = kmalloc(GELUN*2);
    for (int l = 0; l < NL; l++) if (!LP[l]) LP[l] = kmalloc(sizeof(struct lparams));
    if (!exp_tab || !gelu_tab) { printf("%s", "local: no memory\n"); return -1; }
    for (int l = 0; l < NL; l++) if (!LP[l]) { printf("%s", "local: no memory\n"); return -1; }
    unsigned char *buf = kmalloc(160*1024);
    if (!buf) { printf("%s", "local: no memory\n"); return -1; }
    int n = mfs_read_file("/localai.bin", buf, 160*1024);
    if (n <= 0) { printf("%s", "local: model not found (put /localai.bin on disk)\n"); return -1; }
    if (buf[0]!='X'||buf[1]!='A'||buf[2]!='I'||buf[3]!='1') { printf("%s", "local: bad magic\n"); return -1; }
    unsigned char *p = buf + 4;
    int cfg[5];
    for (int i = 0; i < 5; i++) { cfg[i] = (p[0]<<24)|(p[1]<<16)|(p[2]<<8)|p[3]; p += 4; }
    if (cfg[0]!=V||cfg[1]!=CTX||cfg[2]!=D||cfg[3]!=NH||cfg[4]!=NL) {
        printf("%s", "local: config mismatch\n"); return -1;
    }
    for (int i = 0; i < EXPN; i++) { exp_tab[i] = (i16)((p[0]<<8)|p[1]); p += 2; }
    for (int i = 0; i < GELUN; i++) { gelu_tab[i] = (i16)((p[0]<<8)|p[1]); p += 2; }
    /* v1.56 修复：wte/wpe 的 scale 与权重也是交错存放，原写法连读两个 scale 导致错位 */
    sc_wte = ((i32)p[0]<<24)|((i32)p[1]<<16)|((i32)p[2]<<8)|p[3]; p += 4;
    wte = (i8*)p; p += V*D;
    sc_wpe = ((i32)p[0]<<24)|((i32)p[1]<<16)|((i32)p[2]<<8)|p[3]; p += 4;
    wpe = (i8*)p; p += CTX*D;
    for (int l = 0; l < NL; l++) {
        struct lparams *P = LP[l];
        i16 *q16s[4] = { P->ln1g, P->ln1b, P->ln2g, P->ln2b };
        for (int k = 0; k < 4; k++)
            for (int d = 0; d < D; d++) { q16s[k][d] = (i16)((p[0]<<8)|p[1]); p += 2; }
        i32 *b32s[4] = { P->bqkv, P->bo, P->b1, P->b2 };
        int b32n[4] = { D3, D, D4, D };
        for (int k = 0; k < 4; k++)
            for (int d = 0; d < b32n[k]; d++) {
                b32s[k][d] = ((i32)p[0]<<24)|((i32)p[1]<<16)|((i32)p[2]<<8)|p[3]; p += 4;
            }
        i32 *scs[4] = { &P->sc_wqkv, &P->sc_wo, &P->sc_w1, &P->sc_w2 };
        int wn[4] = { D*D3, D*D, D*D4, D4*D };
        i8 *ws[4] = { P->wqkv, P->wo, P->w1, P->w2 };
        /* v1.56 修复：文件里 scale+权重是交错存放的，原写法先连读 4 个 scale 导致整体错位 */
        for (int k = 0; k < 4; k++) {
            *scs[k] = ((i32)p[0]<<24)|((i32)p[1]<<16)|((i32)p[2]<<8)|p[3]; p += 4;
            for (int d = 0; d < wn[k]; d++) ws[k][d] = (i8)(*p++);
        }
    }
    /* v1.56 新增：最终 LN 的 lnfg/lnfb 此前从未写入文件也从未加载（全零） */
    for (int d = 0; d < D; d++) { lnfg[d] = (i16)((p[0]<<8)|p[1]); p += 2; }
    for (int d = 0; d < D; d++) { lnfb[d] = (i16)((p[0]<<8)|p[1]); p += 2; }
    lai_ready = 1;
    printf("%s", "local: model ready (int8, Q12 fixed-point)\n");
    return 0;
}

/* 人话 -> 命令；成功把命令写进 out（以 0 结尾），返回命令长度；失败 -1 */
int localai_run(const char *phrase, char *out, int cap) {
    if (!lai_ready) {
        if (localai_load() != 0) return -1;
    }
    /* v1.56 修复：前向缓冲此前从未分配（xbuf=NULL，一推理就 PAGE FAULT） */
    if (!bufs_ready && alloc_bufs() != 0) return -1;
    unsigned char win[CTX];
    const char *pre = "问：", *suf = "\n答：";
    unsigned char prompt[512];
    int pn = 0;
    for (int i = 0; pre[i]; i++) prompt[pn++] = (unsigned char)pre[i];
    for (int i = 0; phrase[i] && pn < 500; i++) prompt[pn++] = (unsigned char)phrase[i];
    for (int i = 0; suf[i]; i++) prompt[pn++] = (unsigned char)suf[i];
    if (pn < CTX) {
        for (int i = 0; i < CTX-pn; i++) win[i] = ' ';
        for (int i = 0; i < pn; i++) win[CTX-pn+i] = prompt[i];
    } else {
        for (int i = 0; i < CTX; i++) win[i] = prompt[pn-CTX+i];
    }
    i32 logits[V];
    int on = 0;
    for (int step = 0; step < 48 && on < cap-1; step++) {
        forward_last(logits, win);
        int bv = 0; i32 best = -1 << 30;   /* v1.56 修复：原 1<<30 导致 argmax 永远选不中 */
        for (int v = 0; v < V; v++) if (logits[v] > best) { best = logits[v]; bv = v; }
        if (bv == '\n') break;
        out[on++] = (char)bv;
        for (int i = 0; i < CTX-1; i++) win[i] = win[i+1];
        win[CTX-1] = (unsigned char)bv;
    }
    out[on] = 0;
    return on;
}

int localai_loaded(void) { return lai_ready; }
