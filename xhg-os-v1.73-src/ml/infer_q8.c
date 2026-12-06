/* 沙箱 int8 对照解释器：逐行复刻 kernel/localai.c 的 Q12 定点推理，
 * 读 localai.bin（大端）。用来隔离「导出 bug」和「内核 bug」。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define V   256
#define CTX 48
#define D   64
#define NH  4
#define NL  2
#define HD  (D/NH)
#define D3  (3*D)
#define D4  (4*D)
#define Q12 4096
#define EXPN 1024
#define GELUN 2048

typedef signed char i8;
typedef short i16;
typedef int i32;

static i8 *wte, *wpe;
static i32 sc_wte, sc_wpe;
static i16 lnfg[D], lnfb[D];
typedef struct {
    i16 ln1g[D], ln1b[D], ln2g[D], ln2b[D];
    i32 bqkv[D3], bo[D], b1[D4], b2[D];
    i8 wqkv[D*D3], wo[D*D], w1[D*D4], w2[D4*D];
    i32 sc_wqkv, sc_wo, sc_w1, sc_w2;
} lparams;
static lparams LP[NL];
static i16 exp_tab[EXPN], gelu_tab[GELUN];
static i32 xbuf[(NL+1)*CTX*D], h1[CTX*D], qkv[CTX*D3], att[CTX*D], ao[CTX*D],
           h2[CTX*D], m1[CTX*D4], m2[CTX*D], xf[CTX*D], probs[NH*CTX*CTX];
#define X(l) (xbuf + (l)*CTX*D)

static i32 rd_i32(unsigned char **p){ i32 v=((i32)(*p)[0]<<24)|((*p)[1]<<16)|((*p)[2]<<8)|(*p)[3]; *p+=4; return v; }
static i16 rd_i16(unsigned char **p){ i16 v=((*p)[0]<<8)|(*p)[1]; *p+=2; return v; }

static i32 q8_to_q12(i8 v, i32 sc){ return ((i32)v * sc) >> 4; }
static i32 isqrt32(i32 v){
    if (v <= 0) return 0;
    i32 s = 0;
    /* v1.56 修复：原实现 e 步长为 2 只试偶数位，sqrt 差 ~2.5 倍；改逐位贪心 */
    for (int e = 15; e >= 0; e--) {
        i32 t = s + (1 << e);
        if (t <= v / t) { s = t; }
    }
    return s;
}
static void ln_q12(i32 *y, const i32 *x, const i16 *g, const i16 *b, int rows) {
    for (int t = 0; t < rows; t++) {
        i32 mu = 0;
        long long var = 0;   /* v1.56 修复：e*e 累加 64 位 */
        for (int d = 0; d < D; d++) mu += x[t*D+d];
        mu /= D;
        for (int d = 0; d < D; d++) { i32 e = x[t*D+d]-mu; var += (long long)e*e; }
        var /= D;
        i32 std = (var > 2147483647LL) ? 46340 : isqrt32((i32)var);
        if (std == 0) std = 1;
        for (int d = 0; d < D; d++) {
            i32 xh = (x[t*D+d]-mu) * Q12 / std;
            y[t*D+d] = (i32)((long long)xh * g[d] >> 12) + b[d];
        }
    }
}
static void forward_last(i32 *out, const unsigned char *win) {
    for (int t = 0; t < CTX; t++)
        for (int d = 0; d < D; d++)
            X(0)[t*D+d] = q8_to_q12(wte[win[t]*D+d], sc_wte)
                        + q8_to_q12(wpe[t*D+d], sc_wpe);
    for (int l = 0; l < NL; l++) {
        lparams *P = &LP[l];
        ln_q12(h1, X(l), P->ln1g, P->ln1b, CTX);
        for (int t = 0; t < CTX; t++)
            for (int d = 0; d < D3; d++) {
                i32 acc = 0;
                for (int i = 0; i < D; i++) acc += (i32)P->wqkv[i*D3+d] * h1[t*D+i];
                qkv[t*D3+d] = (i32)((long long)acc * P->sc_wqkv >> 16) + P->bqkv[d];
            }
        for (int h = 0; h < NH; h++) {
            i32 *Pr = probs + h*CTX*CTX;
            for (int t = 0; t < CTX; t++) {
                const i32 *Q = qkv+t*D3+h*HD;
                i32 mx = -1 << 30, sum = 0;
                for (int t2 = 0; t2 <= t; t2++) {
                    const i32 *K = qkv+t2*D3+D+h*HD;
                    long long s64 = 0;
                    for (int d = 0; d < HD; d++) s64 += (long long)Q[d]*K[d];
                    i32 s = (i32)(s64 >> 14);
                    Pr[t2*CTX+t] = s;
                    if (s > mx) mx = s;
                }
                for (int t2 = 0; t2 <= t; t2++) {
                    i32 e = mx - Pr[t2*CTX+t];   /* v1.56 修复：e>=0 才是 exp 的正确索引方向 */
                    int idx = e >> 6;
                    if (idx >= EXPN) idx = EXPN-1;
                    Pr[t2*CTX+t] = exp_tab[idx];
                    sum += exp_tab[idx];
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
                ao[t*D+d] = (i32)((long long)acc * P->sc_wo >> 16) + P->bo[d];
                X(l+1)[t*D+d] = X(l)[t*D+d] + ao[t*D+d];
            }
        ln_q12(h2, X(l+1), P->ln2g, P->ln2b, CTX);
        for (int t = 0; t < CTX; t++)
            for (int d = 0; d < D4; d++) {
                i32 acc = 0;
                for (int i = 0; i < D; i++) acc += (i32)P->w1[i*D4+d] * h2[t*D+i];
                m1[t*D4+d] = (i32)((long long)acc * P->sc_w1 >> 16) + P->b1[d];
                int gi = (m1[t*D4+d] + 32768) >> 5;
                if (gi < 0) gi = 0; if (gi >= GELUN) gi = GELUN-1;
                m1[t*D4+d] = gelu_tab[gi];
            }
        for (int t = 0; t < CTX; t++)
            for (int d = 0; d < D; d++) {
                i32 acc = 0;
                for (int i = 0; i < D4; i++) acc += (i32)P->w2[i*D+d] * m1[t*D4+i];
                m2[t*D+d] = (i32)((long long)acc * P->sc_w2 >> 16) + P->b2[d];
                X(l+1)[t*D+d] += m2[t*D+d];
            }
    }
    ln_q12(xf, X(NL), lnfg, lnfb, CTX);
    int t = CTX-1;
    for (int v = 0; v < V; v++) {
        i32 acc = 0;
        for (int d = 0; d < D; d++) acc += (i32)wte[v*D+d] * xf[t*D+d];
        out[v] = (i32)((long long)acc * sc_wte >> 16);
    }
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s localai.bin [phrase]\n", argv[0]); return 1; }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror("open"); return 1; }
    static unsigned char buf[200*1024];
    int n = fread(buf, 1, sizeof(buf), f);
    fclose(f);
    unsigned char *p = buf;
    if (memcmp(p, "XAI1", 4)) { fprintf(stderr, "bad magic\n"); return 1; }
    p += 4;
    int cfg[5];
    for (int i = 0; i < 5; i++) cfg[i] = rd_i32(&p);
    if (cfg[0]!=V||cfg[1]!=CTX||cfg[2]!=D||cfg[3]!=NH||cfg[4]!=NL) {
        fprintf(stderr, "config mismatch: %d %d %d %d %d\n", cfg[0],cfg[1],cfg[2],cfg[3],cfg[4]);
        return 1;
    }
    for (int i = 0; i < EXPN; i++) exp_tab[i] = rd_i16(&p);
    for (int i = 0; i < GELUN; i++) gelu_tab[i] = rd_i16(&p);
    /* v1.56 修复：wte/wpe 的 scale 与权重交错存放 */
    sc_wte = rd_i32(&p);
    wte = (i8*)p; p += V*D;
    sc_wpe = rd_i32(&p);
    wpe = (i8*)p; p += CTX*D;
    for (int l = 0; l < NL; l++) {
        lparams *P = &LP[l];
        i16 *q16s[4] = { P->ln1g, P->ln1b, P->ln2g, P->ln2b };
        for (int k = 0; k < 4; k++)
            for (int d = 0; d < D; d++) q16s[k][d] = rd_i16(&p);
        i32 *b32s[4] = { P->bqkv, P->bo, P->b1, P->b2 };
        int b32n[4] = { D3, D, D4, D };
        for (int k = 0; k < 4; k++)
            for (int d = 0; d < b32n[k]; d++) b32s[k][d] = rd_i32(&p);
        i32 *scs[4] = { &P->sc_wqkv, &P->sc_wo, &P->sc_w1, &P->sc_w2 };
        int wn[4] = { D*D3, D*D, D*D4, D4*D };
        i8 *ws[4] = { P->wqkv, P->wo, P->w1, P->w2 };
        /* v1.56 修复：文件里 scale+权重交错存放，原写法先连读 4 个 scale 导致错位 */
        for (int k = 0; k < 4; k++) {
            *scs[k] = rd_i32(&p);
            for (int d = 0; d < wn[k]; d++) ws[k][d] = (i8)(*p++);
        }
    }
    /* v1.56 新增：最终 LN 参数 */
    for (int d = 0; d < D; d++) lnfg[d] = rd_i16(&p);
    for (int d = 0; d < D; d++) lnfb[d] = rd_i16(&p);
    fprintf(stderr, "loaded, consumed %d of %d bytes\n", (int)(p-buf), n);

    const char *phrase = argc > 2 ? argv[2] : "看看有什么文件";
    unsigned char prompt[512]; int pn = 0;
    const char *pre = "问：", *suf = "\n答：";
    for (int i = 0; pre[i]; i++) prompt[pn++] = pre[i];
    for (int i = 0; phrase[i]; i++) prompt[pn++] = phrase[i];
    for (int i = 0; suf[i]; i++) prompt[pn++] = suf[i];
    unsigned char win[CTX];
    if (pn < CTX) {
        memset(win, ' ', CTX-pn);
        memcpy(win+CTX-pn, prompt, pn);
    } else memcpy(win, prompt+pn-CTX, CTX);

    i32 logits[V];
    printf("%s -> ", phrase);
    for (int step = 0; step < 48; step++) {
        forward_last(logits, win);
        int bv = 0; i32 best = -1 << 30;   /* v1.56 修复：原 1<<30 导致 argmax 永远选不中 */
        for (int v = 0; v < V; v++) if (logits[v] > best) { best = logits[v]; bv = v; }
        if (bv == '\n') break;
        putchar(bv);
        fflush(stdout);
        for (int i = 0; i < CTX-1; i++) win[i] = win[i+1];
        win[CTX-1] = (unsigned char)bv;
    }
    printf("\n");
    return 0;
}
