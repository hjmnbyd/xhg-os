/* v1.74 性能基准：glibc 动态程序，bench 命令加载。
 * 五项：syscall 往返 / memcpy 带宽 / fork+wait / pthread 建拆 / malloc 抖动。
 * 计时用 CLOCK_MONOTONIC（内核 100Hz tick，10ms 粒度），
 * 每项自适应加倍循环次数直到跑满 0.3 秒以上，把粒度误差摊薄。
 * 期望输出五行 BENCH 结果 + bench done，退出码 0。 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <time.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <pthread.h>

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* 自适应：从 iters0 起成倍加量，直到单轮耗时 >= 0.3s，返回每秒次数 */
static double adaptive_rate(long iters0, double (*fn)(long)) {
    long iters = iters0;
    double dt = 0;
    for (int round = 0; round < 12; round++) {
        double t0 = now_sec();
        fn(iters);
        dt = now_sec() - t0;
        if (dt >= 0.3) return (double)iters / dt;
        iters *= 2;
    }
    return (double)iters / dt;   /* 12 轮还没到 0.3s：按最后一轮报 */
}

/* 1. syscall 往返：getpid 走真内核调用路径（进兼容层分发再回来） */
static double bench_syscall(long iters) {
    volatile pid_t sink = 0;
    for (long i = 0; i < iters; i++) sink += getpid();
    return 0;
}

/* 2. memcpy 带宽：8MB 块来回抄（按字节量折算）。
 * 每轮读回一个字节（volatile），防 -O2 把死存储的 memcpy 删掉。 */
static char ba[8 << 20], bb[8 << 20];
static volatile long sink;
static double bench_memcpy(long iters) {
    memset(ba, 0x5A, sizeof(ba));
    for (long i = 0; i < iters; i++) {
        memcpy(bb, ba, sizeof(ba));
        sink += bb[(i * 4096UL) & (sizeof(bb) - 1)];
    }
    return 0;
}

/* 3. fork + wait：进程创建/销毁全流程 */
static double bench_fork(long iters) {
    for (long i = 0; i < iters; i++) {
        pid_t p = fork();
        if (p == 0) _exit(0);
        waitpid(p, NULL, 0);
    }
    return 0;
}

static void *thread_noop(void *arg) { (void)arg; return NULL; }

/* 4. pthread 建拆：clone(CLONE_VM) + join */
static double bench_pthread(long iters) {
    for (long i = 0; i < iters; i++) {
        pthread_t t;
        pthread_create(&t, NULL, thread_noop, NULL);
        pthread_join(t, NULL);
    }
    return 0;
}

/* 5. malloc 抖动：1KB 块分配即释放，走 brk 堆。
 * volatile 读回防 -O2 把 malloc/free 对和死存储一起删掉。 */
static double bench_malloc(long iters) {
    for (long i = 0; i < iters; i++) {
        char *p = malloc(1024);
        if (p) { p[0] = 1; sink += p[511]; }
        free(p);
    }
    return 0;
}

int main(void) {
    printf("== XHG OS bench (100Hz tick) ==\n");

    printf("BENCH syscall getpid : %.0f ops/s\n",
           adaptive_rate(1000, bench_syscall));
    printf("BENCH memcpy 8MB     : %.1f MB/s\n",
           adaptive_rate(1, bench_memcpy) * (8.0 * 1024 * 1024) / (1024.0 * 1024.0));
    printf("BENCH fork+wait      : %.1f /s\n",
           adaptive_rate(10, bench_fork));
    printf("BENCH pthread cr+jn  : %.1f /s\n",
           adaptive_rate(20, bench_pthread));
    printf("BENCH malloc 1KB     : %.0f ops/s\n",
           adaptive_rate(10000, bench_malloc));

    printf("bench done\n");
    return 0;
}
