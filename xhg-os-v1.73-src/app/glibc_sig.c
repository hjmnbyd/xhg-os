/* glibc_sig.c — v1.30 演示：信号补全（sigaction/sigprocmask/rt_sigreturn）
 * 静态 glibc 编译，放 62000 号扇区，shell 里 linux12 启动。
 * 四段验收：
 *   ① signal() 装 handler → kill 自己 → handler 打印 → 正常返回继续跑
 *     （证明信号帧搭对、rt_sigreturn 恢复现场没走丢）；
 *   ② sigaction 装 handler（走 glibc 的 SA_RESTORER restorer）；
 *   ③ sigprocmask 阻塞后 kill 不触发（挂起不投递）；
 *   ④ 解除阻塞后补投递（阻塞期间欠的信号补上）。
 * 先在沙箱 Linux 上直接跑过，再装进 MiniOS 用 linux12 命令跑。 */
#include <stdio.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

static volatile int got1 = 0, got2 = 0;
static volatile int last_sig = 0;

static void handler(int sig) {
    last_sig = sig;
    if (sig == SIGUSR1) got1 = 1; else got2 = 1;
    printf("  [handler] caught signal %d\n", sig);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);   /* 不缓冲：输出按真实顺序出现 */

    /* ---- ① signal() + kill：handler 触发并体面返回 ---- */
    if (signal(SIGUSR1, handler) == SIG_ERR) { printf("[sig] signal() failed\n"); return 1; }
    printf("[sig] handler installed for SIGUSR1\n");
    kill(getpid(), SIGUSR1);
    printf("[sig] after kill: got=%d last=%d (expect 1/10)\n", got1, last_sig);
    if (!got1 || last_sig != SIGUSR1) { printf("[sig] FAIL step1\n"); return 1; }

    /* ---- ② sigaction 装 SIGUSR2（glibc 会带 SA_RESTORER） ---- */
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = handler;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGUSR2, &sa, 0) != 0) { printf("[sig] sigaction failed\n"); return 1; }
    printf("[sig] sigaction installed for SIGUSR2\n");

    /* ---- ③ 阻塞 SIGUSR2 后 kill：挂起但不投递 ---- */
    sigset_t block, old;
    sigemptyset(&block);
    sigaddset(&block, SIGUSR2);
    if (sigprocmask(SIG_BLOCK, &block, &old) != 0) { printf("[sig] sigprocmask failed\n"); return 1; }
    kill(getpid(), SIGUSR2);
    printf("[sig] blocked kill: got2=%d (expect 0)\n", got2);
    if (got2) { printf("[sig] FAIL step3\n"); return 1; }

    /* ---- ④ 解除阻塞：欠的 SIGUSR2 立刻补投递 ---- */
    sigprocmask(SIG_SETMASK, &old, 0);
    printf("[sig] after unblock: got2=%d (expect 1)\n", got2);
    if (!got2) { printf("[sig] FAIL step4\n"); return 1; }

    printf("[sig] signal works!\n");
    return 0;
}
