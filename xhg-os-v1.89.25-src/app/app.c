/* ============================================================
 * MiniOS v1.0 — 演示程序 app
 * 平时躺在磁盘镜像的 32 号扇区，`run` 命令把它读进内存、
 * 拷到 0x200000（它链接的地址），然后跳进去执行。
 * v1.0：kapi 又长了四个新本事——删文件、给别的任务捎信、
 * 取信、看系统时间。程序演示一遍全套。
 * ============================================================ */

typedef unsigned int u32;

struct kapi {
    void (*printf)(const char *, ...);
    void (*set_color)(char);
    int  (*fs_write)(const char *, const char *);
    const char *(*fs_read)(const char *);
    int  (*spawn)(void (*)(void));
    void (*notify)(const char *);
    void (*sleep)(u32);
    /* v1.0 新增 */
    int  (*fs_del)(const char *);
    int  (*mbox_send)(int, const char *);
    int  (*mbox_recv)(int, char *);
    u32  (*ticks)(void);
};

static struct kapi *gk;             /* spawn 出的任务也要用 kapi */

/* app 造出来的后台任务：打三次招呼就安静睡觉。
   注意：任务绝不能 return，否则 iret 会跳进垃圾地址。 */
static void app_task(void) {
    for (int i = 1; i <= 3; i++) {
        gk->sleep(300);                       /* 睡 3 秒 */
        if (i == 1) gk->notify("app task reporting in!");
        else if (i == 2) gk->notify("still alive, sleeping is nice");
        else gk->notify("that's all, going quiet now");
    }
    for (;;) gk->sleep(10000);                /* 永远睡下去 */
}

/* 放进 .text.entry，保证它是程序的第一字节 */
__attribute__((section(".text.entry")))
int app_main(struct kapi *k) {
    gk = k;
    k->set_color(0x0B);
    k->printf("=== hello, I am an app loaded from disk! ===\n");
    k->set_color(0x0F);

    /* 本事 1：借内核的手写文件、读回来 */
    int r = k->fs_write("applog", "written by the app via kapi");
    if (r == 0) k->printf("app: wrote file 'applog' via syscall\n");
    else k->printf("app: fs_write failed (%d)\n", r);
    const char *data = k->fs_read("applog");
    if (data) k->printf("app: read back: %s\n", data);

    /* 本事 2（v1.0）：给心跳任务捎封信，它会念出来并回 ack */
    if (k->mbox_send(0, "hello from the app!") == 0)
        k->printf("app: mailed 'hello from the app!' to heartbeat\n");
    else
        k->printf("app: mailbox full\n");

    /* 本事 3（v1.0）：看一眼系统时间 */
    k->printf("app: system ticks now %d\n", k->ticks());

    /* 本事 4（v1.0）：用完就删，不留垃圾 */
    if (k->fs_del("applog") == 0)
        k->printf("app: deleted 'applog', clean exit\n");
    else
        k->printf("app: fs_del failed\n");

    /* 现场造个后台任务 */
    int id = k->spawn(app_task);
    if (id >= 0) k->printf("app: spawned task %d, it will greet you\n", id);
    else k->printf("app: spawn failed (%d)\n", id);

    k->set_color(0x0A);
    k->printf("app says goodbye.\n");
    k->set_color(0x0F);
    return 42;
}
