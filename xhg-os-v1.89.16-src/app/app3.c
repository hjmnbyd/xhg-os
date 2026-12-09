/* ============================================================
 * MiniOS v1.1 — ring 3 用户程序（ELF 格式）
 * 这是 MiniOS 第一个跑在用户特权级的程序：摸不到内核函数，
 * 想要服务就 int 0x80（rax=调用号，rdi/rsi=参数）。
 * 编译成标准 ELF64，躺在磁盘 64 号扇区，`run3` 命令加载。
 * ============================================================ */

typedef unsigned int u32;
typedef unsigned long u64;

/* 系统调用号（内核 sys.c 里有一份对应的） */
#define SYS_PRINT   1
#define SYS_EXIT    2
#define SYS_SLEEP   3
#define SYS_TICKS   4
#define SYS_FSWRITE 5
#define SYS_FSREAD  6

static long sys(long n, long a, long b) {
    long r;
    asm volatile("int $0x80" : "=a"(r) : "a"(n), "D"(a), "S"(b));
    return r;
}

void app_main(void) {
    sys(SYS_PRINT, (long)"[u] hello from ring 3!\n", 0);
    sys(SYS_PRINT, (long)"[u] I am user code - kernel is off limits\n", 0);

    u32 t = (u32)sys(SYS_TICKS, 0, 0);
    sys(SYS_PRINT, (long)"[u] system ticks: ", 0);
    /* 迷你内核 printf 不在这，手动把数字变字符串 */
    char buf[16];
    int i = 0;
    if (t == 0) buf[i++] = '0';
    while (t) { buf[i++] = '0' + (char)(t % 10); t /= 10; }
    buf[i++] = '\n';
    buf[i] = 0;
    /* 倒序修正 */
    for (int j = 0; j < i / 2; j++) {
        char tmp = buf[j]; buf[j] = buf[i - 1 - j]; buf[i - 1 - j] = tmp;
    }
    sys(SYS_PRINT, (long)buf, 0);

    sys(SYS_PRINT, (long)"[u] sleeping 2 seconds...\n", 0);
    sys(SYS_SLEEP, 200, 0);

    sys(SYS_PRINT, (long)"[u] writing a file via syscall...\n", 0);
    sys(SYS_FSWRITE, (long)"ufile", (long)"written by ring3 app");

    sys(SYS_PRINT, (long)"[u] all done, exiting with code 42\n", 0);
    sys(SYS_EXIT, 42, 0);

    for (;;) ;   /* 不会到这：exit 已经把控制权还给内核 */
}
