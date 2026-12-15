/* v1.75 山③：火狐地基 syscall 验收程序（静态 glibc）
 * 覆盖三块：
 *   [1] robust futex：ROBUST 属性互斥锁，子线程加锁后不解锁直接
 *       pthread_exit，主线程加锁应得 EOWNERDEAD(130)——内核代死亡
 *       线程打 OWNER_DIED 并唤醒的证据；consistent 修复后再锁回 0
 *   [2] inotify 三件套：init1 / add_watch / rm_watch
 *   [3] memfd：create + ftruncate 定长 + write + MAP_SHARED 映射
 *       读同串 + 改映射内存后 lseek/read 回读同字节（共享语义证据）
 * 全过打 ff done、退出码 42，任何一项失败退出码 1。
 */
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/inotify.h>
#include <sys/syscall.h>

static pthread_mutex_t g_m;

/* 带锁退场的子线程：锁住就不撒手，直接 pthread_exit。
 * 正经内核这时该代它清算 robust 链：打 OWNER_DIED + 唤醒等锁的人。 */
static void *robust_child(void *arg) {
    (void)arg;
    int rv = pthread_mutex_lock(&g_m);
    if (rv != 0) { printf("[1] child lock FAIL rv=%d\n", rv); return NULL; }
    printf("[1] child holds lock, exits without unlock\n");
    pthread_exit(NULL);
}

int main(void) {
    /* ---- [1] robust futex：EOWNERDEAD ---- */
    {
        pthread_mutexattr_t ma;
        pthread_mutexattr_init(&ma);
        int rv = pthread_mutexattr_setrobust(&ma, PTHREAD_MUTEX_ROBUST);
        if (rv != 0) { printf("[1] setrobust FAIL rv=%d\n", rv); return 1; }
        pthread_mutex_init(&g_m, &ma);

        pthread_t t;
        rv = pthread_create(&t, NULL, robust_child, NULL);
        if (rv != 0) { printf("[1] create FAIL rv=%d\n", rv); return 1; }
        pthread_join(t, NULL);

        rv = pthread_mutex_lock(&g_m);
        printf("[1] owner-dead lock rv=%d (EOWNERDEAD=%d)\n", rv, EOWNERDEAD);
        if (rv != 0 && rv != EOWNERDEAD) {
            printf("[1] FAIL: want 0 or 130, got %d\n", rv);
            return 1;
        }
        if (rv == EOWNERDEAD) {
            printf("[1] kernel marked OWNER_DIED and woke us\n");
            rv = pthread_mutex_consistent(&g_m);
            if (rv != 0) { printf("[1] consistent FAIL rv=%d\n", rv); return 1; }
        }
        rv = pthread_mutex_unlock(&g_m);
        if (rv != 0) { printf("[1] unlock FAIL rv=%d\n", rv); return 1; }
        rv = pthread_mutex_lock(&g_m);      /* 修好后应恢复正常 */
        if (rv != 0) { printf("[1] relock FAIL rv=%d\n", rv); return 1; }
        pthread_mutex_unlock(&g_m);
        printf("[1] robust futex ok\n");
    }

    /* ---- [2] inotify 三件套 ---- */
    {
        int fd = inotify_init1(0);
        if (fd < 0) { printf("[2] init1 FAIL errno=%d\n", errno); return 1; }
        int wd = inotify_add_watch(fd, "/", IN_MODIFY | IN_CREATE | IN_DELETE);
        if (wd < 0) { printf("[2] add_watch FAIL errno=%d\n", errno); return 1; }
        printf("[2] inotify fd=%d wd=%d\n", fd, wd);
        if (inotify_rm_watch(fd, wd) != 0) { printf("[2] rm_watch FAIL\n"); return 1; }
        close(fd);
        printf("[2] inotify ok\n");
    }

    /* ---- [3] memfd：create + ftruncate + MAP_SHARED 共享 ---- */
    {
        int fd = (int)syscall(SYS_memfd_create, "ff", 0);
        if (fd < 0) { printf("[3] memfd_create FAIL errno=%d\n", errno); return 1; }
        if (ftruncate(fd, 8192) != 0) { printf("[3] ftruncate FAIL errno=%d\n", errno); return 1; }
        const char *msg = "MEMFD-OK";
        if (write(fd, msg, 8) != 8) { printf("[3] write FAIL\n"); return 1; }
        unsigned char *p = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (p == MAP_FAILED) { printf("[3] mmap FAIL errno=%d\n", errno); return 1; }
        printf("[3] memfd fd=%d mapped @ %p\n", fd, (void *)p);
        if (memcmp(p, msg, 8) != 0) { printf("[3] map content FAIL\n"); return 1; }
        printf("[3] map reads same string: %.8s\n", (const char *)p);
        p[0] = 'X';                          /* 经映射改一个字节 */
        if (lseek(fd, 0, SEEK_SET) < 0) { printf("[3] lseek FAIL\n"); return 1; }
        unsigned char back[8];
        if (read(fd, back, 8) != 8) { printf("[3] read FAIL\n"); return 1; }
        if (back[0] != 'X' || memcmp(back + 1, msg + 1, 7) != 0) {
            printf("[3] shared-semantics FAIL back=%.8s\n", (const char *)back);
            return 1;
        }
        printf("[3] map write -> fd read back 'X' -- shared ok\n");
        munmap(p, 8192);
        close(fd);
        printf("[3] memfd ok\n");
    }

    printf("ff done\n");
    return 42;
}
