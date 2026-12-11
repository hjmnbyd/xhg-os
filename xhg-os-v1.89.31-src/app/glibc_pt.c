/* v1.67：pthread 验收——ring3 多线程
 * 两个线程各加 5000 次锁保护的计数，join 收返回值。
 * 底下走的系统调用：clone(CLONE_VM|SETTLS|PARENT_SETTID|
 * CHILD_CLEARTID) 建线程、futex(WAIT/WAKE) 锁与 join、
 * gettid、exit（线程走 thread_exit，主进程收全家）。
 * 期望输出：counter=10000 ret1=10 ret2=20，退出码 42。 */
#include <pthread.h>
#include <stdio.h>

static pthread_mutex_t mtx = PTHREAD_MUTEX_INITIALIZER;
static int counter = 0;

static void *worker(void *arg) {
    long id = (long)arg;
    for (int i = 0; i < 5000; i++) {
        pthread_mutex_lock(&mtx);
        counter++;
        pthread_mutex_unlock(&mtx);
    }
    return (void *)(10 + id);       /* 0 号线程回 10，1 号回 20 */
}

int main(void) {
    pthread_t t1, t2;
    pthread_create(&t1, 0, worker, (void *)0);
    pthread_create(&t2, 0, worker, (void *)1);

    void *r1 = 0, *r2 = 0;
    pthread_join(t1, &r1);
    pthread_join(t2, &r2);

    printf("threads done counter=%d ret1=%ld ret2=%ld\n",
           counter, (long)r1, (long)r2);
    return 42;
}
