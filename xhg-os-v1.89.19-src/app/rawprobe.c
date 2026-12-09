/* rawprobe.c — v1.22 探针：直接 syscall 验证 35/230/293 */
#include <stdio.h>
#include <unistd.h>
#include <time.h>
#include <sys/syscall.h>

int main(void) {
    struct timespec t0, t1, req = {1, 0};
    clock_gettime(CLOCK_MONOTONIC, &t0);
    long r = syscall(35, &req, (void *)0);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    printf("[probe] nanosleep(35) ret=%ld t0={%ld,%ld} t1={%ld,%ld}\n",
           r, t0.tv_sec, t0.tv_nsec, t1.tv_sec, t1.tv_nsec);

    req.tv_sec = 1; req.tv_nsec = 0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    r = syscall(230, 0, 0, &req, (void *)0);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    printf("[probe] clock_nanosleep(230) ret=%ld t0={%ld,%ld} t1={%ld,%ld}\n",
           r, t0.tv_sec, t0.tv_nsec, t1.tv_sec, t1.tv_nsec);

    int fds[2];
    r = syscall(293, fds, 0);
    printf("[probe] pipe2(293) ret=%ld fds={%d,%d}\n", r, fds[0], fds[1]);
    if (r == 0) {
        const char *msg = "hi from pipe2\n";
        long w = syscall(1, fds[1], msg, 14);
        char buf[64] = {0};
        long rd = syscall(0, fds[0], buf, 63);
        syscall(3, fds[0]); syscall(3, fds[1]);
        printf("[probe] wrote %ld read %ld: %s", w, rd, buf);
    }
    return 0;
}
