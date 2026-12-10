/* v1.69：完整调度器验收——wait4 真阻塞 + futex 点名唤醒
 * 测试 1：fork 子进程，子用 timerfd+poll 睡约 1 秒（不 busy loop），
 *   exit(7)；父 wait4 真睡等收尸，验证 status == 7<<8。
 *   若 wait4 不阻塞只轮询，父会在子睡时抢跑，状态对不上。
 * 测试 2：pthread 两线程，B 线程睡 1 秒后写 fword=0 并
 *   FUTEX_WAKE 点名；主线程 FUTEX_WAIT 等在 fword 上。
 *   若 WAKE 坏了主线程永远醒不来——挂死本身就是证据。
 * 期望输出：child exit status=0x700 → futex woken fword=0 →
 *   sch done，退出码 42。 */
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <sys/syscall.h>
#include <sys/timerfd.h>
#include <poll.h>
#include <pthread.h>

#ifndef FUTEX_WAIT
#define FUTEX_WAIT 0
#endif
#ifndef FUTEX_WAKE
#define FUTEX_WAKE 1
#endif

static int fword = 1;   /* 初值 1；B 线程睡醒后清 0 再 WAKE */

static void sleep_ms(int ms) {
    int tfd = timerfd_create(CLOCK_MONOTONIC, 0);
    struct itimerspec its;
    its.it_interval.tv_sec = 0; its.it_interval.tv_nsec = 0;
    its.it_value.tv_sec = ms / 1000;
    its.it_value.tv_nsec = (long)(ms % 1000) * 1000000L;
    timerfd_settime(tfd, 0, &its, NULL);
    poll(&(struct pollfd){ .fd = tfd, .events = POLLIN }, 1, ms + 500);
    close(tfd);
}

static void *worker_b(void *arg) {
    (void)arg;
    sleep_ms(1000);                 /* 睡真觉，让主线程先挂到 futex 上 */
    fword = 0;                      /* glibc 惯例：先改值再 WAKE */
    syscall(SYS_futex, &fword, FUTEX_WAKE, 1, NULL, NULL, 0);
    return NULL;
}

int main(void) {
    /* ---- 测试 1：wait4 阻塞收尸 ---- */
    pid_t pid = fork();
    if (pid == 0) {
        sleep_ms(1000);             /* 子进程睡 1 秒再退，父进程必须真等 */
        _exit(7);
    }
    int st = 0;
    pid_t got = waitpid(pid, &st, 0);   /* 真阻塞：父进程挂牌睡大觉 */
    printf("child exit status=0x%x (pid=%d got=%d)\n",
           st, pid, got);               /* 期望 0x700 */
    if (st != (7 << 8) || got != pid) {
        printf("sch FAIL wait4\n");
        return 1;
    }

    /* ---- 测试 2：futex WAIT/WAKE 点名唤醒 ---- */
    pthread_t b;
    pthread_create(&b, NULL, worker_b, NULL);
    while (fword == 1) {                /* 值还是 1 就挂到 futex 队列上 */
        long r = syscall(SYS_futex, &fword, FUTEX_WAIT, 1, NULL, NULL, 0);
        if (r == -1) break;             /* EINTR 等意外，退出循环看值 */
    }
    pthread_join(b, NULL);
    printf("futex woken fword=%d\n", fword);   /* 期望 0 */
    if (fword != 0) {
        printf("sch FAIL futex\n");
        return 2;
    }

    printf("sch done\n");
    return 42;
}
