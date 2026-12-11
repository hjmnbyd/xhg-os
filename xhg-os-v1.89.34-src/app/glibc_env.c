/* glibc_env.c — v1.29 演示：环境变量（getenv + execve envp）
 * 静态 glibc 编译，放 60000 号扇区，shell 里 linux11 启动。
 * 两段验收：
 *   ① 父进程：getenv 读到 shell export 进内核环境块的变量
 *     （glibc 的 getenv 不走 syscall，直接读 _start 拿到的 envp——
 *      能读到就证明内核布栈时 envp 是真内容）；
 *   ② fork + execve：把新环境块传给 /bin/envdump（自己），
 *      子进程模式读到 execve 传来的 GREETING/FROM。
 * 父子模式用 argv[1] 区分：execve 捕获的 argv 会原样上栈。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "child") == 0) {
        /* ---- 子进程模式：读 execve 传来的环境块 ---- */
        const char *g = getenv("GREETING");
        const char *f = getenv("FROM");
        printf("[env-child] GREETING=%s\n", g ? g : "(null)");
        printf("[env-child] FROM=%s\n", f ? f : "(null)");
        printf("[env-child] child read the execve envp!\n");
        return 0;
    }

    /* ---- ① 父进程：getenv 读 shell export 的变量 ---- */
    const char *g = getenv("GREETING");
    printf("[env] getenv(GREETING) = %s\n", g ? g : "(null)");
    const char *p = getenv("PATH");
    printf("[env] getenv(PATH) = %s\n", p ? p : "(null)");

    /* ---- ② fork + execve：给子进程传全新环境块 ---- */
    char *childargv[] = { (char *)"/bin/envdump", (char *)"child", (char *)0 };
    char *childenv[] = { (char *)"GREETING=hello-from-execve",
                         (char *)"FROM=env-demo", (char *)0 };
    pid_t pid = fork();
    if (pid < 0) {
        printf("[env] fork failed\n");
        return 1;
    }
    if (pid == 0) {
        execve("/bin/envdump", childargv, childenv);
        printf("[env] execve failed\n");
        _exit(1);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    printf("[env] child exit code=%d\n", WEXITSTATUS(st));
    printf("[env] env works!\n");
    return 0;
}
