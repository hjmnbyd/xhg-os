/* ============================================================
 * MiniOS v1.34 — W^X 验收程序（wxtest 命令加载）
 * 故意往自己的代码页写一笔——v1.34 之后用户代码页是只读的，
 * 这一笔该被页保护拦下：内核打红字、程序了断、shell 活着。
 * v1.33 之前用户区整段可写，这笔会悄悄改掉机器码，谁也不知道。
 * ============================================================ */
#include <stdio.h>
#include <stdint.h>

int main(void) {
    printf("wxtest: my code lives around 0x400000\n");
    printf("wxtest: now writing to my OWN code page (should be blocked)...\n");
    fflush(stdout);
    volatile uint32_t *code = (volatile uint32_t *)0x401000;
    *code = 0x41414141;              /* 应触发 #PF：写只读代码页 */
    printf("wxtest: BLOCK FAILED - you should never see this line\n");
    return 1;
}
