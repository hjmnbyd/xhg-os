/* v1.72：系统级 glibc 运行时验收——libm 动态链接。
 * gcc 默认动态编译 + -lm：ELF 里 DT_NEEDED 带着 libc.so.6 和
 * libm.so.6 两条，ld.so 得按搜索路径把两个库都找齐、补好重定位，
 * 程序才能跑。sqrt/pow 算对了就说明 libm 真被链接进来了
 * （编译器把 sqrt 内建展开成 sqrtsd 指令，pow 不会——pow 对了
 * 才是真链接）。 */
#include <stdio.h>
#include <math.h>

int main(void) {
    double a = sqrt(144.0);
    double b = pow(1.5, 10.0);
    double c = fmod(17.0, 5.0);
    printf("libm dyn link test\n");
    printf("sqrt(144)=%.1f\n", a);
    printf("pow(1.5,10)=%.4f\n", b);
    printf("fmod(17,5)=%.1f\n", c);
    if (a == 12.0 && c == 2.0 && b > 57.6650 && b < 57.6651) {
        printf("libm OK: 12.0 / 57.6650 / 2.0\n");
        return 0;
    }
    printf("libm WRONG results\n");
    return 9;
}
