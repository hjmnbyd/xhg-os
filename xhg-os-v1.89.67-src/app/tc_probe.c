/* 探针：逐调用定位 termios 崩溃点 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <termios.h>

int main(void) {
    struct termios old, t;
    printf("P1 before tcgetattr\n"); fflush(stdout);
    if (tcgetattr(0, &old) != 0) { printf("P2 tcgetattr FAIL\n"); return 1; }
    printf("P3 tcgetattr ok lflag=%x\n", (unsigned)old.c_lflag); fflush(stdout);
    t = old;
    t.c_lflag &= ~(tcflag_t)ECHO;
    printf("P4 before tcsetattr\n"); fflush(stdout);
    if (tcsetattr(0, TCSANOW, &t) != 0) { printf("P5 tcsetattr FAIL\n"); return 1; }
    printf("P6 tcsetattr ok, reading...\n"); fflush(stdout);
    char pw[64];
    ssize_t n = read(0, pw, sizeof pw - 1);
    printf("P7 read got %zd\n", n); fflush(stdout);
    tcsetattr(0, TCSANOW, &old);
    printf("P8 restored, exit\n");
    return 0;
}
