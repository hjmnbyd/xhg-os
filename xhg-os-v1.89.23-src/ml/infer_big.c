/* xhg-infer: 加载 model.bin, 人话 -> XHG OS 命令
 * 用法: ./infer model.bin "看看有什么文件"
 *       ./infer model.bin          (交互模式, 每行一句, 空行退出)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define V   256
#define CTX 48
#define D   192
#define NH  6
#define NL  6
#define HD  (D/NH)
#define D3  (3*D)
#define D4  (4*D)

typedef struct {
  float *ln1g,*ln1b,*wqkv,*bqkv,*wo,*bo,*ln2g,*ln2b,*w1,*b1,*w2,*b2;
} Layer;
static float *wte,*wpe,*lnfg,*lnfb;
static Layer L[NL];

static void ln_fwd(float* y, const float* x, const float* g, const float* b, int rows){
  for(int t=0;t<rows;t++){
    float mu=0,var=0;
    for(int d=0;d<D;d++) mu+=x[t*D+d];
    mu/=D;
    for(int d=0;d<D;d++){ float e=x[t*D+d]-mu; var+=e*e; }
    var/=D; float std=1.0f/sqrtf(var+1e-5f);
    for(int d=0;d<D;d++) y[t*D+d]=(x[t*D+d]-mu)*std*g[d]+b[d];
  }
}
static void matmul(float* y, const float* a, const float* w, int rows, int ni, int no){
  for(int r=0;r<rows;r++){
    float* yr=y+r*no; const float* ar=a+r*ni;
    for(int o=0;o<no;o++) yr[o]=0;
    for(int i=0;i<ni;i++){
      float av=ar[i]; const float* wr=w+i*no;
      for(int o=0;o<no;o++) yr[o]+=av*wr[o];
    }
  }
}
static float gelu_f(float x){
  float u=0.7978845608f*(x+0.044715f*x*x*x);
  return 0.5f*x*(1.0f+tanhf(u));
}

/* 对 buf(长度>=CTX) 的最后一个位置算 logits, 输出 next 分布 */
static void last_logits(float* out, const unsigned char* buf){
  static float x[NL+1][CTX*D], h1[CTX*D], qkv[CTX*D3], att[CTX*D], ao[CTX*D];
  static float h2[CTX*D], m1[CTX*D4], m1g[CTX*D4], m2[CTX*D], xf[CTX*D];
  static int init=0; (void)init;
  for(int t=0;t<CTX;t++)
    for(int d=0;d<D;d++)
      x[0][t*D+d]=wte[buf[t]*D+d]+wpe[t*D+d];
  for(int l=0;l<NL;l++){
    Layer* Ly=&L[l];
    ln_fwd(h1, x[l], Ly->ln1g, Ly->ln1b, CTX);
    matmul(qkv, h1, Ly->wqkv, CTX, D, D3);
    for(int t=0;t<CTX;t++) for(int d=0;d<D3;d++) qkv[t*D3+d]+=Ly->bqkv[d];
    for(int h=0;h<NH;h++){
      const float* Q=qkv+h*HD; const float* K=qkv+D+h*HD; const float* Vv=qkv+2*D+h*HD;
      float scale=1.0f/sqrtf((float)HD);
      for(int t=0;t<CTX;t++){
        float mx=-1e30f, pr[CTX], sum=0;
        for(int t2=0;t2<=t;t2++){
          float s=0;
          for(int d=0;d<HD;d++) s+=Q[t*D3+d]*K[t2*D3+d];
          s*=scale; pr[t2]=s; if(s>mx) mx=s;
        }
        for(int t2=0;t2<=t;t2++){ pr[t2]=expf(pr[t2]-mx); sum+=pr[t2]; }
        float* outp=att+t*D+h*HD;
        for(int d=0;d<HD;d++) outp[d]=0;
        for(int t2=0;t2<=t;t2++){
          float p=pr[t2]/sum;
          for(int d=0;d<HD;d++) outp[d]+=p*Vv[t2*D3+d];
        }
      }
    }
    matmul(ao, att, Ly->wo, CTX, D, D);
    for(int t=0;t<CTX;t++) for(int d=0;d<D;d++) ao[t*D+d]+=Ly->bo[d];
    for(int t=0;t<CTX;t++) for(int d=0;d<D;d++) x[l+1][t*D+d]=x[l][t*D+d]+ao[t*D+d];
    ln_fwd(h2, x[l+1], Ly->ln2g, Ly->ln2b, CTX);
    matmul(m1, h2, Ly->w1, CTX, D, D4);
    for(int t=0;t<CTX;t++) for(int d=0;d<D4;d++){
      m1[t*D4+d]+=Ly->b1[d];
      m1g[t*D4+d]=gelu_f(m1[t*D4+d]);
    }
    matmul(m2, m1g, Ly->w2, CTX, D4, D);
    for(int t=0;t<CTX;t++) for(int d=0;d<D;d++) m2[t*D+d]+=Ly->b2[d];
    for(int t=0;t<CTX;t++) for(int d=0;d<D;d++) x[l+1][t*D+d]+=m2[t*D+d];
  }
  ln_fwd(xf, x[NL], lnfg, lnfb, CTX);
  int t=CTX-1;
  float mx=-1e30f;
  for(int v=0;v<V;v++){
    float s=0;
    for(int d=0;d<D;d++) s+=xf[t*D+d]*wte[v*D+d];
    out[v]=s; if(s>mx) mx=s;
  }
  float sum=0;
  for(int v=0;v<V;v++){ out[v]=expf(out[v]-mx); sum+=out[v]; }
  for(int v=0;v<V;v++) out[v]/=sum;
}

int main(int argc, char** argv){
  if(argc<2){ fprintf(stderr,"usage: %s model.bin [phrase]\n", argv[0]); return 1; }
  FILE* f=fopen(argv[1],"rb"); if(!f){ fprintf(stderr,"no model\n"); return 1; }
  int cfg[5];
  if(fread(cfg,4,5,f)!=5) return 1;
  if(cfg[0]!=V||cfg[1]!=CTX||cfg[2]!=D||cfg[3]!=NH||cfg[4]!=NL){
    fprintf(stderr,"model config mismatch\n"); return 1;
  }
  wte=malloc(V*D*4); wpe=malloc(CTX*D*4); lnfg=malloc(D*4); lnfb=malloc(D*4);
  if(fread(wte,4,V*D,f)!=(size_t)(V*D)) return 1;
  if(fread(wpe,4,CTX*D,f)!=(size_t)(CTX*D)) return 1;
  if(fread(lnfg,4,D,f)!=(size_t)D) return 1;
  if(fread(lnfb,4,D,f)!=(size_t)D) return 1;
  for(int l=0;l<NL;l++){
    Layer* Ly=&L[l];
    Ly->ln1g=malloc(D*4); Ly->ln1b=malloc(D*4);
    Ly->ln2g=malloc(D*4); Ly->ln2b=malloc(D*4);
    Ly->wqkv=malloc(D*D3*4); Ly->bqkv=malloc(D3*4);
    Ly->wo=malloc(D*D*4); Ly->bo=malloc(D*4);
    Ly->w1=malloc(D*D4*4); Ly->b1=malloc(D4*4);
    Ly->w2=malloc(D4*D*4); Ly->b2=malloc(D*4);
    if(fread(Ly->ln1g,4,D,f)!=(size_t)D) return 1;
    if(fread(Ly->ln1b,4,D,f)!=(size_t)D) return 1;
    if(fread(Ly->wqkv,4,D*D3,f)!=(size_t)(D*D3)) return 1;
    if(fread(Ly->bqkv,4,D3,f)!=(size_t)D3) return 1;
    if(fread(Ly->wo,4,D*D,f)!=(size_t)(D*D)) return 1;
    if(fread(Ly->bo,4,D,f)!=(size_t)D) return 1;
    if(fread(Ly->ln2g,4,D,f)!=(size_t)D) return 1;
    if(fread(Ly->ln2b,4,D,f)!=(size_t)D) return 1;
    if(fread(Ly->w1,4,D*D4,f)!=(size_t)(D*D4)) return 1;
    if(fread(Ly->b1,4,D4,f)!=(size_t)D4) return 1;
    if(fread(Ly->w2,4,D4*D,f)!=(size_t)(D4*D)) return 1;
    if(fread(Ly->b2,4,D,f)!=(size_t)D) return 1;
  }
  fclose(f);

  float logits[V];
  unsigned char win[CTX];
  char line[512];
  int interactive = (argc<=2);
  while(1){
    const char* phrase;
    if(interactive){
      if(!fgets(line,sizeof(line),stdin)) break;
      int n=strlen(line);
      while(n>0&&(line[n-1]=='\n'||line[n-1]=='\r')) line[--n]=0;
      if(n==0) break;
      phrase=line;
    } else phrase=argv[2];

    /* prompt = "问：" + phrase + "\n答：" */
    unsigned char prompt[1024]; int pn=0;
    const char* pre="问："; const char* suf="\n答：";
    memcpy(prompt+pn,pre,strlen(pre)); pn+=strlen(pre);
    memcpy(prompt+pn,phrase,strlen(phrase)); pn+=strlen(phrase);
    memcpy(prompt+pn,suf,strlen(suf)); pn+=strlen(suf);
    if(pn<CTX){ memset(win,' ',CTX-pn); memcpy(win+CTX-pn,prompt,pn); }
    else memcpy(win,prompt+pn-CTX,CTX);

    printf("%s -> ", phrase);
    for(int step=0;step<64;step++){
      last_logits(logits,win);
      /* 温度采样 0.7, top 保留 */
      float best=0; int bv=0;
      for(int v=0;v<V;v++) if(logits[v]>best){ best=logits[v]; bv=v; }
      if(bv=='\n') break;
      putchar(bv); fflush(stdout);
      memmove(win,win+1,CTX-1); win[CTX-1]=(unsigned char)bv;
    }
    printf("\n");
    if(!interactive) break;
  }
  return 0;
}
