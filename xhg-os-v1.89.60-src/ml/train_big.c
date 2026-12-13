/* xhg-train: char-level GPT trainer in pure C (XHG OS 附属项目)
 * 模型: byte-vocab transformer, 参数约 0.6M, CPU 可训
 * 用法: ./train corpus.txt [steps] [model_out]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#define V   256      /* byte vocab */
#define CTX 48       /* context length */
#define D   192       /* model dim */
#define NH  6        /* heads */
#define NL  6        /* layers */
#define B   8        /* batch */
#define HD  (D/NH)
#define D3  (3*D)
#define D4  (4*D)

static float randn(void){
  float u=(float)rand()/RAND_MAX, v=(float)rand()/RAND_MAX;
  if(u<1e-6f) u=1e-6f;
  return sqrtf(-2.0f*logf(u))*cosf(6.2831853f*v);
}

typedef struct {
  float *ln1g,*ln1b,*wqkv,*bqkv,*wo,*bo,*ln2g,*ln2b,*w1,*b1,*w2,*b2;
} Layer;
typedef struct {
  float *wte,*wpe,*lnfg,*lnfb;
  Layer L[NL];
} Model;

static Model M;

/* ---- Adam 参数注册表 ----
 * 0:wte 1:wpe 2:lnfg 3:lnfb
 * 每层 l (基址 4+l*12): 0:ln1g 1:ln1b 2:wqkv 3:bqkv 4:wo 5:bo 6:ln2g 7:ln2b 8:w1 9:b1 10:w2 11:b2
 */
#define NPMAX 128
#define IDX(l,k) (4+(l)*12+(k))
static float *P[NPMAX], *G[NPMAX], *MA[NPMAX], *MV[NPMAX];
static int NP=0, PSZ[NPMAX];
static void reg(float *p, int n){
  P[NP]=p; PSZ[NP]=n; G[NP]=calloc(n,sizeof(float));
  MA[NP]=calloc(n,sizeof(float)); MV[NP]=calloc(n,sizeof(float));
  NP++;
}
static void alloc_model(void){
  int i,l;
  M.wte=malloc(V*D*4); M.wpe=malloc(CTX*D*4);
  M.lnfg=malloc(D*4);  M.lnfb=malloc(D*4);
  for(i=0;i<V*D;i++) M.wte[i]=randn()*0.02f;
  for(i=0;i<CTX*D;i++) M.wpe[i]=randn()*0.01f;
  for(i=0;i<D;i++){ M.lnfg[i]=1.0f; M.lnfb[i]=0.0f; }
  for(l=0;l<NL;l++){
    Layer* L=&M.L[l];
    L->ln1g=malloc(D*4); L->ln1b=malloc(D*4);
    L->ln2g=malloc(D*4); L->ln2b=malloc(D*4);
    L->wqkv=malloc(D*D3*4); L->bqkv=malloc(D3*4);
    L->wo=malloc(D*D*4);    L->bo=malloc(D*4);
    L->w1=malloc(D*D4*4);   L->b1=malloc(D4*4);
    L->w2=malloc(D4*D*4);   L->b2=malloc(D*4);
    for(i=0;i<D;i++){ L->ln1g[i]=1; L->ln1b[i]=0; L->ln2g[i]=1; L->ln2b[i]=0; }
    for(i=0;i<D*D3;i++) L->wqkv[i]=randn()*0.02f;
    for(i=0;i<D3;i++) L->bqkv[i]=0;
    for(i=0;i<D*D;i++) L->wo[i]=randn()*0.02f;
    for(i=0;i<D;i++) L->bo[i]=0;
    for(i=0;i<D*D4;i++) L->w1[i]=randn()*0.02f;
    for(i=0;i<D4;i++) L->b1[i]=0;
    for(i=0;i<D4*D;i++) L->w2[i]=randn()*0.02f;
    for(i=0;i<D;i++) L->b2[i]=0;
  }
  reg(M.wte,V*D); reg(M.wpe,CTX*D); reg(M.lnfg,D); reg(M.lnfb,D);
  for(l=0;l<NL;l++){
    Layer* L=&M.L[l];
    reg(L->ln1g,D); reg(L->ln1b,D); reg(L->wqkv,D*D3); reg(L->bqkv,D3);
    reg(L->wo,D*D); reg(L->bo,D); reg(L->ln2g,D); reg(L->ln2b,D);
    reg(L->w1,D*D4); reg(L->b1,D4); reg(L->w2,D4*D); reg(L->b2,D);
  }
}

/* ---- 每样本缓存 ---- */
typedef struct {
  float *x[NL+1], *h1[NL], *qkv[NL], *att[NL], *ao[NL], *h2[NL], *m1[NL], *m1g[NL], *m2[NL];
  float *probs[NL];       /* NH*CTX*CTX */
  float *xf, *logits;     /* CTX*D, CTX*V */
  float *dx[NL+1], *dh1[NL], *dqkv[NL], *datt[NL], *dao[NL], *dh2[NL], *dm1[NL], *dm2[NL];
  float *dx2t, *dx1t, *dxf, *dlogits;
  float ds[CTX];
} Cache;

static Cache CB[B];
static void alloc_caches(void){
  int b,l;
  for(b=0;b<B;b++){
    Cache* c=&CB[b];
    for(l=0;l<=NL;l++){ c->x[l]=malloc(CTX*D*4); c->dx[l]=malloc(CTX*D*4); }
    for(l=0;l<NL;l++){
      c->h1[l]=malloc(CTX*D*4);  c->dh1[l]=malloc(CTX*D*4);
      c->qkv[l]=malloc(CTX*D3*4);c->dqkv[l]=malloc(CTX*D3*4);
      c->att[l]=malloc(CTX*D*4); c->ao[l]=malloc(CTX*D*4); c->dao[l]=malloc(CTX*D*4);
      c->datt[l]=malloc(CTX*D*4);
      c->h2[l]=malloc(CTX*D*4);  c->dh2[l]=malloc(CTX*D*4);
      c->m1[l]=malloc(CTX*D4*4); c->m1g[l]=malloc(CTX*D4*4);
      c->dm1[l]=malloc(CTX*D4*4);
      c->m2[l]=malloc(CTX*D*4);  c->dm2[l]=malloc(CTX*D*4);
      c->probs[l]=malloc(NH*CTX*CTX*4);
    }
    c->xf=malloc(CTX*D*4);  c->dxf=malloc(CTX*D*4);
    c->logits=malloc(CTX*V*4); c->dlogits=malloc(CTX*V*4);
    c->dx2t=malloc(CTX*D*4); c->dx1t=malloc(CTX*D*4);
  }
}

static void ln_fwd(float* y, const float* x, const float* g, const float* b, int rows){
  int t,d;
  for(t=0;t<rows;t++){
    float mu=0,var=0;
    for(d=0;d<D;d++) mu+=x[t*D+d];
    mu/=D;
    for(d=0;d<D;d++){ float e=x[t*D+d]-mu; var+=e*e; }
    var/=D; float std=1.0f/sqrtf(var+1e-5f);
    for(d=0;d<D;d++) y[t*D+d]=(x[t*D+d]-mu)*std*g[d]+b[d];
  }
}
static void ln_bwd(float* dx, const float* dy, const float* x,
                   const float* g, float* dg, float* db, int rows){
  int t,d;
  for(t=0;t<rows;t++){
    float mu=0,var=0,s1=0,s2=0;
    for(d=0;d<D;d++) mu+=x[t*D+d];
    mu/=D;
    for(d=0;d<D;d++){ float e=x[t*D+d]-mu; var+=e*e; }
    var/=D; float std=1.0f/sqrtf(var+1e-5f);
    for(d=0;d<D;d++){
      float xh=(x[t*D+d]-mu)*std;
      dg[d]+=dy[t*D+d]*xh; db[d]+=dy[t*D+d];
      s1+=dy[t*D+d]*g[d]; s2+=dy[t*D+d]*g[d]*xh;
    }
    for(d=0;d<D;d++){
      float xh=(x[t*D+d]-mu)*std;
      float dxh=dy[t*D+d]*g[d];
      dx[t*D+d]=(dxh - s1/D - xh*s2/D)*std;
    }
  }
}
static void matmul(float* y, const float* a, const float* w, int rows, int ni, int no){
  int r,i,o;
  for(r=0;r<rows;r++){
    float* yr=y+r*no; const float* ar=a+r*ni;
    for(o=0;o<no;o++) yr[o]=0;
    for(i=0;i<ni;i++){
      float av=ar[i]; const float* wr=w+i*no;
      for(o=0;o<no;o++) yr[o]+=av*wr[o];
    }
  }
}
static float gelu_f(float x){
  float u=0.7978845608f*(x+0.044715f*x*x*x);
  return 0.5f*x*(1.0f+tanhf(u));
}
static float gelu_d(float x){
  float u=0.7978845608f*(x+0.044715f*x*x*x);
  float th=tanhf(u);
  return 0.5f*(1.0f+th)+0.5f*x*(1.0f-th*th)*0.7978845608f*(1.0f+3.0f*0.044715f*x*x);
}

/* 前向单样本; 返回交叉熵和 */
static float forward(Cache* c, const unsigned char* tok){
  int t,l,d,h,v;
  float loss=0;
  for(t=0;t<CTX;t++)
    for(d=0;d<D;d++)
      c->x[0][t*D+d]=M.wte[tok[t]*D+d]+M.wpe[t*D+d];
  for(l=0;l<NL;l++){
    Layer* L=&M.L[l];
    ln_fwd(c->h1[l], c->x[l], L->ln1g, L->ln1b, CTX);
    matmul(c->qkv[l], c->h1[l], L->wqkv, CTX, D, D3);
    for(t=0;t<CTX;t++) for(d=0;d<D3;d++) c->qkv[l][t*D3+d]+=L->bqkv[d];
    for(h=0;h<NH;h++){
      float* Pr=c->probs[l]+h*CTX*CTX;
      const float* Q=c->qkv[l]+h*HD;
      const float* K=c->qkv[l]+D+h*HD;
      const float* Vv=c->qkv[l]+2*D+h*HD;
      float scale=1.0f/sqrtf((float)HD);
      for(t=0;t<CTX;t++){
        float mx=-1e30f;
        for(int t2=0;t2<=t;t2++){
          float s=0;
          for(d=0;d<HD;d++) s+=Q[t*D3+d]*K[t2*D3+d];
          s*=scale; Pr[t2*CTX+t]=s; if(s>mx) mx=s;
        }
        float sum=0;
        for(int t2=0;t2<=t;t2++){ Pr[t2*CTX+t]=expf(Pr[t2*CTX+t]-mx); sum+=Pr[t2*CTX+t]; }
        for(int t2=0;t2<=t;t2++) Pr[t2*CTX+t]/=sum;
        float* out=c->att[l]+t*D+h*HD;
        for(d=0;d<HD;d++) out[d]=0;
        for(int t2=0;t2<=t;t2++){
          float p=Pr[t2*CTX+t];
          for(d=0;d<HD;d++) out[d]+=p*Vv[t2*D3+d];
        }
      }
    }
    matmul(c->ao[l], c->att[l], L->wo, CTX, D, D);
    for(t=0;t<CTX;t++) for(d=0;d<D;d++) c->ao[l][t*D+d]+=L->bo[d];
    for(t=0;t<CTX;t++) for(d=0;d<D;d++) c->x[l+1][t*D+d]=c->x[l][t*D+d]+c->ao[l][t*D+d];
    ln_fwd(c->h2[l], c->x[l+1], L->ln2g, L->ln2b, CTX);
    matmul(c->m1[l], c->h2[l], L->w1, CTX, D, D4);
    for(t=0;t<CTX;t++) for(d=0;d<D4;d++){
      c->m1[l][t*D4+d]+=L->b1[d];
      c->m1g[l][t*D4+d]=gelu_f(c->m1[l][t*D4+d]);
    }
    matmul(c->m2[l], c->m1g[l], L->w2, CTX, D4, D);
    for(t=0;t<CTX;t++) for(d=0;d<D;d++) c->m2[l][t*D+d]+=L->b2[d];
    for(t=0;t<CTX;t++) for(d=0;d<D;d++) c->x[l+1][t*D+d]+=c->m2[l][t*D+d];
  }
  ln_fwd(c->xf, c->x[NL], M.lnfg, M.lnfb, CTX);
  for(t=0;t<CTX;t++){
    float mx=-1e30f;
    const float* xr=c->xf+t*D;
    for(v=0;v<V;v++){
      float s=0;
      for(d=0;d<D;d++) s+=xr[d]*M.wte[v*D+d];
      c->logits[t*V+v]=s; if(s>mx) mx=s;
    }
    float sum=0;
    for(v=0;v<V;v++){ c->logits[t*V+v]=expf(c->logits[t*V+v]-mx); sum+=c->logits[t*V+v]; }
    for(v=0;v<V;v++) c->logits[t*V+v]/=sum;
    int tgt=tok[t+1];
    loss+=-logf(c->logits[t*V+tgt]+1e-9f);
  }
  return loss;
}

/* 反传单样本; gscale = 1/(B*CTX) */
static void backward(Cache* c, const unsigned char* tok, float gscale){
  int t,l,d,d2,d3,d4,h,v,t1,t2;
  for(t=0;t<CTX;t++){
    int tgt=tok[t+1];
    for(v=0;v<V;v++) c->dlogits[t*V+v]=c->logits[t*V+v]*gscale;
    c->dlogits[t*V+tgt]-=gscale;
    for(d=0;d<D;d++) c->dxf[t*D+d]=0;
    for(v=0;v<V;v++){
      float g=c->dlogits[t*V+v]; if(g==0) continue;
      const float* wr=M.wte+v*D;
      for(d=0;d<D;d++) c->dxf[t*D+d]+=g*wr[d];
    }
  }
  for(v=0;v<V;v++) for(t=0;t<CTX;t++){
    float g=c->dlogits[t*V+v]; if(g==0) continue;
    float* gr=G[0]+v*D;
    const float* xr=c->xf+t*D;
    for(d=0;d<D;d++) gr[d]+=g*xr[d];
  }
  ln_bwd(c->dx[NL], c->dxf, c->x[NL], M.lnfg, G[2], G[3], CTX);
  for(l=NL-1;l>=0;l--){
    Layer* L=&M.L[l];
    /* mlp: dx[l+1] 分成 dm2(进mlp) 和 dx[l](残差) */
    for(t=0;t<CTX;t++) for(d=0;d<D;d++){
      c->dm2[l][t*D+d]=c->dx[l+1][t*D+d];
      c->dx[l][t*D+d]=c->dx[l+1][t*D+d];
    }
    for(t=0;t<CTX;t++) for(d4=0;d4<D4;d4++){
      float s=0; for(d=0;d<D;d++) s+=c->dm2[l][t*D+d]*L->w2[d4*D+d];
      c->dm1[l][t*D4+d4]=s*gelu_d(c->m1[l][t*D4+d4]);
    }
    for(d4=0;d4<D4;d4++) for(d=0;d<D;d++){
      float s=0; for(t=0;t<CTX;t++) s+=c->m1g[l][t*D4+d4]*c->dm2[l][t*D+d];
      G[IDX(l,10)][d4*D+d]+=s;
    }
    for(d=0;d<D;d++){ float s=0; for(t=0;t<CTX;t++) s+=c->dm2[l][t*D+d]; G[IDX(l,11)][d]+=s; }
    for(t=0;t<CTX;t++) for(d=0;d<D;d++){
      float s=0; for(d4=0;d4<D4;d4++) s+=c->dm1[l][t*D4+d4]*L->w1[d*D4+d4];
      c->dh2[l][t*D+d]=s;
    }
    for(d=0;d<D;d++) for(d4=0;d4<D4;d4++){
      float s=0; for(t=0;t<CTX;t++) s+=c->h2[l][t*D+d]*c->dm1[l][t*D4+d4];
      G[IDX(l,8)][d*D4+d4]+=s;
    }
    for(d4=0;d4<D4;d4++){ float s=0; for(t=0;t<CTX;t++) s+=c->dm1[l][t*D4+d4]; G[IDX(l,9)][d4]+=s; }
    ln_bwd(c->dx2t, c->dh2[l], c->x[l+1], L->ln2g, G[IDX(l,6)], G[IDX(l,7)], CTX);
    for(t=0;t<CTX;t++) for(d=0;d<D;d++) c->dx[l][t*D+d]+=c->dx2t[t*D+d];
    /* attention 分支: dao = dx[l] (对 x2 的总梯度) */
    for(t=0;t<CTX;t++) for(d=0;d<D;d++) c->dao[l][t*D+d]=c->dx[l][t*D+d];
    for(t=0;t<CTX;t++) for(d=0;d<D;d++){
      float s=0; for(d2=0;d2<D;d2++) s+=c->dao[l][t*D+d2]*L->wo[d2*D+d];
      c->datt[l][t*D+d]=s;
    }
    for(d=0;d<D;d++) for(d2=0;d2<D;d2++){
      float s=0; for(t=0;t<CTX;t++) s+=c->att[l][t*D+d]*c->dao[l][t*D+d2];
      G[IDX(l,4)][d*D+d2]+=s;
    }
    for(d2=0;d2<D;d2++){ float s=0; for(t=0;t<CTX;t++) s+=c->dao[l][t*D+d2]; G[IDX(l,5)][d2]+=s; }
    for(h=0;h<NH;h++){
      float* Pr=c->probs[l]+h*CTX*CTX;
      const float* Q=c->qkv[l]+h*HD;
      const float* K=c->qkv[l]+D+h*HD;
      const float* Vv=c->qkv[l]+2*D+h*HD;
      float scale=1.0f/sqrtf((float)HD);
      float *dQ=c->dqkv[l]+h*HD, *dK=c->dqkv[l]+D+h*HD, *dV=c->dqkv[l]+2*D+h*HD;
      for(t=0;t<CTX;t++) for(d=0;d<HD;d++){ dQ[t*D3+d]=0; dK[t*D3+d]=0; dV[t*D3+d]=0; }
      for(t1=0;t1<CTX;t1++){
        const float* datt=c->datt[l]+t1*D+h*HD;
        for(t2=0;t2<=t1;t2++){
          float s=0; for(d=0;d<HD;d++) s+=datt[d]*Vv[t2*D3+d];
          c->ds[t2]=s;
          float p=Pr[t2*CTX+t1];
          for(d=0;d<HD;d++) dV[t2*D3+d]+=p*datt[d];
        }
        float dsum=0; for(t2=0;t2<=t1;t2++) dsum+=c->ds[t2]*Pr[t2*CTX+t1];
        for(t2=0;t2<=t1;t2++){
          float dp=Pr[t2*CTX+t1]*(c->ds[t2]-dsum);
          for(d=0;d<HD;d++){
            dQ[t1*D3+d]+=dp*K[t2*D3+d]*scale;
            dK[t2*D3+d]+=dp*Q[t1*D3+d]*scale;
          }
        }
      }
    }
    for(t=0;t<CTX;t++) for(d=0;d<D;d++){
      float s=0; for(d3=0;d3<D3;d3++) s+=c->dqkv[l][t*D3+d3]*L->wqkv[d*D3+d3];
      c->dh1[l][t*D+d]=s;
    }
    for(d=0;d<D;d++) for(d3=0;d3<D3;d3++){
      float s=0; for(t=0;t<CTX;t++) s+=c->h1[l][t*D+d]*c->dqkv[l][t*D3+d3];
      G[IDX(l,2)][d*D3+d3]+=s;
    }
    for(d3=0;d3<D3;d3++){ float s=0; for(t=0;t<CTX;t++) s+=c->dqkv[l][t*D3+d3]; G[IDX(l,3)][d3]+=s; }
    ln_bwd(c->dx1t, c->dh1[l], c->x[l], L->ln1g, G[IDX(l,0)], G[IDX(l,1)], CTX);
    for(t=0;t<CTX;t++) for(d=0;d<D;d++) c->dx[l][t*D+d]+=c->dx1t[t*D+d];
  }
  /* v1.56 修复：位置编码梯度——dx[0] 齐了才加，此前 wpe 一直没学 */
  for(t=0;t<CTX;t++)
    for(d=0;d<D;d++) G[1][t*D+d]+=c->dx[0][t*D+d];
}

int main(int argc, char** argv){
  const char* path = argc>1?argv[1]:"corpus.txt";
  long steps = argc>2?atol(argv[2]):2000;
  const char* out = argc>3?argv[3]:"model.bin";
  srand(42);
  FILE* f=fopen(path,"rb"); if(!f){ fprintf(stderr,"no corpus\n"); return 1; }
  fseek(f,0,SEEK_END); long n=ftell(f); fseek(f,0,SEEK_SET);
  unsigned char* data=malloc(n); if(fread(data,1,n,f)!=(size_t)n){ fprintf(stderr,"read err\n"); return 1; }
  fclose(f);
  fprintf(stderr,"corpus %ld bytes\n", n);
  alloc_model(); alloc_caches();
  float lr=1e-3f;
  /* 12-04 断点续传：沙箱重置杀进程后从 ckpt 接着训（Adam 动量不存，重启后短暂热身） */
  long start=0;
  {
    FILE* fc=fopen("model_big_ckpt.bin","rb");
    if(fc){
      int m[6]; long st; float l;
      if(fread(m,4,6,fc)==6 && m[0]==V&&m[1]==CTX&&m[2]==D&&m[3]==NH&&m[4]==NL&&m[5]==777
         && fread(&st,sizeof(long),1,fc)==1 && fread(&l,sizeof(float),1,fc)==1){
        int ok=1;
        for(int i=0;i<NP;i++) if(fread(P[i],4,PSZ[i],fc)!=(size_t)PSZ[i]){ ok=0; break; }
        if(ok){ start=st; lr=l; fprintf(stderr,"resumed from step %ld lr %.5f\n", start, lr); }
      }
      fclose(fc);
    }
  }
  long s0=(long)time(0);
  for(long step=start+1;step<=steps;step++){
    int i,j;
    for(i=0;i<NP;i++) memset(G[i],0,PSZ[i]*4);
    float loss=0;
    unsigned char toks[B][CTX+1];
    for(int b=0;b<B;b++){
      long off = (long)((rand()/(double)RAND_MAX) * (n-CTX-1));
      memcpy(toks[b],data+off,CTX+1);   /* v1.56 修复：前后向必须用同一窗口 */
      loss+=forward(&CB[b],toks[b]);
    }
    loss/=B*CTX;
    float gscale=1.0f/(B*CTX);
    for(int b=0;b<B;b++){
      backward(&CB[b],toks[b],gscale);
    }
    for(i=0;i<NP;i++){
      for(j=0;j<PSZ[i];j++){
        float g=G[i][j];
        MA[i][j]=0.9f*MA[i][j]+0.1f*g;
        MV[i][j]=0.999f*MV[i][j]+0.001f*g*g;
        P[i][j]-=lr*MA[i][j]/(sqrtf(MV[i][j])+1e-8f);
      }
    }
    if(step%20==0||step==1)
      fprintf(stderr,"step %ld loss %.4f lr %.5f elapsed %lds\n", step, loss, lr, (long)time(0)-s0);
    if(step==steps/2) lr=5e-4f;
    if(step==steps*3/4) lr=2e-4f;
    if(step%200==0||step==steps){
      FILE* fc=fopen("model_big_ckpt.bin","wb");
      if(fc){
        int m[6]={V,CTX,D,NH,NL,777};
        fwrite(m,4,6,fc); fwrite(&step,sizeof(long),1,fc); fwrite(&lr,sizeof(float),1,fc);
        for(int i=0;i<NP;i++) fwrite(P[i],4,PSZ[i],fc);
        fclose(fc);
        fprintf(stderr,"ckpt saved at step %ld\n", step);
      }
    }
  }
  FILE* fo=fopen(out,"wb");
  int cfg[5]={V,CTX,D,NH,NL};
  fwrite(cfg,4,5,fo);
  for(int i=0;i<NP;i++) fwrite(P[i],4,PSZ[i],fo);
  fclose(fo);
  fprintf(stderr,"saved %s\n", out);
  return 0;
}
