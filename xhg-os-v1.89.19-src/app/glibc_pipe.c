/* glibc_pipe.c — v1.22 演示：nanosleep + pipe/fork/dup2/exec
 * 静态 glibc 编译，放 38000 号扇区，shell 里 linux8 启动。
 * 两段验收：
 *   ① 睡眠：clock_gettime 记时间 → sleep(1) → 算实际耗时；
 *   ② 管道：pipe + fork，子进程把 stdout 接到管道写端再 exec
 *      /bin/hello，父进程读管道收全部输出，等子进程退出。 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/wait.h>

int main(void) {
    /* ---- ① nanosleep：程序终于会「睡会儿再干」---- */
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    printf("[pipe] sleeping 1 second...\n");
    fflush(stdout);
    sleep(1);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long ms = (t1.tv_sec - t0.tv_sec) * 1000L
            + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
    printf("[pipe] sleep took %ld ms\n", ms);

    /* ---- ② pipe + fork + dup2 + exec：迷你版 shell 管道 ---- */
    int fds[2];
    if (pipe(fds) != 0) {
        printf("[pipe] pipe() failed\n");
        return 1;
    }
    printf("[pipe] pipe ok: read fd=%d write fd=%d\n", fds[0], fds[1]);
    fflush(stdout);

    pid_t pid = fork();
    if (pid < 0) {
        printf("[pipe] fork failed\n");
        return 1;
    }
    if (pid == 0) {
        /* 子进程：把嘴（stdout）接到管子上，再变成 /bin/hello */
        if (dup2(fds[1], 1) != 1) {
            printf("[pipe] child dup2 failed\n");
            _exit(1);
        }
        close(fds[0]);
        close(fds[1]);
        execl("/bin/hello", "hello", (char *)0);
        printf("[pipe] exec failed\n");
        _exit(1);
    }

    /* 父进程：关掉自己这头的写端，然后一直读，读到 EOF 为止 */
    close(fds[1]);
    char buf[512];
    ssize_t n;
    long total = 0;
    while ((n = read(fds[0], buf, sizeof buf)) > 0) {
        fwrite(buf, 1, n, stdout);
        total += n;
    }
    close(fds[0]);

    int status = 0;
    waitpid(pid, &status, 0);
    printf("[pipe] child exit code=%d bytes=%ld\n",
           WEXITSTATUS(status), total);
    printf("[pipe] pipes work!\n");
    return 0;
}
