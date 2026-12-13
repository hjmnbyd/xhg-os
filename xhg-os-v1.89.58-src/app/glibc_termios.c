/* ============================================================
 * glibc_termios.c — MiniOS v1.31 终端模式演示（六步之⑤）
 * 三段：
 *   ① ECHO 关：输密码不回显，读回后打星号长度，恢复原模式
 *   ② ICANON 关：逐字符直读，按 q 退出
 *   ③ ISIG：装 SIGINT handler，Ctrl+C 被接住不杀程序
 * ============================================================ */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <termios.h>
#include <signal.h>

static volatile sig_atomic_t got_int = 0;
static void on_int(int sig) { (void)sig; got_int = 1; }

int main(void) {
    struct termios old, t;

    /* ---- ① 密码不回显 ---- */
    printf("[1] password (echo off), type and press Enter: ");
    fflush(stdout);
    if (tcgetattr(0, &old) != 0) { printf("tcgetattr FAIL\n"); return 1; }
    t = old;
    t.c_lflag &= ~(tcflag_t)ECHO;
    if (tcsetattr(0, TCSANOW, &t) != 0) { printf("tcsetattr FAIL\n"); return 1; }
    char pw[64];
    ssize_t n = read(0, pw, sizeof pw - 1);
    tcsetattr(0, TCSANOW, &old);          /* 先恢复再输出，别让结果也隐形 */
    if (n < 0) n = 0;
    if (n > 0 && pw[n - 1] == '\n') n--;
    pw[n] = 0;
    printf("\n[1] echo was off, got %zd chars: ", n);
    for (ssize_t i = 0; i < n; i++) putchar('*');
    printf("\n");

    /* ---- ② ICANON 关：逐字符 ---- */
    printf("[2] raw mode, press keys (q to quit): ");
    fflush(stdout);
    tcgetattr(0, &t);
    struct termios raw = t;
    raw.c_lflag &= ~(tcflag_t)ICANON;
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    tcsetattr(0, TCSANOW, &raw);
    int cnt = 0, ch;
    do {
        ch = getchar();
        cnt++;
        if (ch != 'q' && ch != EOF) { putchar(ch); fflush(stdout); }
    } while (ch != 'q' && ch != EOF && cnt < 30);
    tcsetattr(0, TCSANOW, &t);
    printf("\n[2] typed %d chars without Enter, done\n", cnt);

    /* ---- ③ ISIG：真实 Ctrl+C 键盘路径被 handler 接住 ----
     * 阻塞在 read(0)：Ctrl+C 进内核 → ISIG → SIGINT 挂起 →
     * read 提前返回 → syscall 边界投递 handler。 */
    printf("[3] SIGINT handler installed, press Ctrl+C...\n");
    fflush(stdout);
    signal(SIGINT, on_int);
    char buf[32];
    while (!got_int) {
        ssize_t r = read(0, buf, sizeof buf);
        (void)r;              /* Ctrl+C 路径 read 提前返回，handler 已置位 */
    }
    printf("[3] caught SIGINT, still alive!\n");

    printf("termios works!\n");
    return 0;
}
