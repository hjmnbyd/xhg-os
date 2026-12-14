#include <stdio.h>
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>
#include <string.h>

/* v1.18：进程家族的验收对象。
 * fork 出的子进程有独立页表和内核栈（调度器按进程切换），
 * wait 阻塞等子进程变僵尸，execve 换程序，kill 发致命信号。
 * 先在沙箱 Linux 上直接跑过，再装进 MiniOS 用 linux4 命令跑。 */
int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);   /* 不缓冲：父子输出按真实顺序出现 */

    printf("[parent] pid=%ld, forking child A...\n", (long)getpid());
    pid_t a = fork();
    if (a == 0) {
        printf("[A]  pid=%ld, my parent=%ld\n", (long)getpid(), (long)getppid());
        for (int i = 1; i <= 3; i++)
            printf("[A]  work step %d done\n", i);
        printf("[A]  exit with code 7\n");
        return 7;
    }
    int st = 0;
    pid_t w = wait(&st);
    printf("[parent] wait() -> pid %ld, exit code %d\n", (long)w, WEXITSTATUS(st));

    printf("[parent] forking child B, exec /bin/hello...\n");
    pid_t b = fork();
    if (b == 0) {
        char *argv[] = {"/bin/hello", 0};
        execve("/bin/hello", argv, 0);
        printf("[B]  exec failed!\n");
        return 3;
    }
    w = wait(&st);
    printf("[parent] wait() -> pid %ld, exit code %d\n", (long)w, WEXITSTATUS(st));

    printf("[parent] forking child C (spin loop) then SIGKILL...\n");
    pid_t c = fork();
    if (c == 0) {
        for (;;) { }                    /* 纯用户态空转：等时钟中断送信号来 */
    }
    kill(c, SIGKILL);
    w = wait(&st);
    printf("[parent] wait() -> pid %ld, killed by signal %d\n", (long)w, WTERMSIG(st));

    printf("[parent] all done.\n");
    return 0;
}
