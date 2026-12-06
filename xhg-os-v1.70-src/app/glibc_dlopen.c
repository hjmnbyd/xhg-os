/* v1.32：dlopen 演示——六步兼容层收官。
 * 动态链接程序（走真 ld.so），运行时 dlopen 加载 /plugin.so
 * （rawtab 裸盘登记，LBA 66000），dlsym 拿函数调用，dlclose 卸载；
 * 错误路径（dlopen 不存在的 .so 返回 NULL 且 dlerror 有信息）一并演示。
 * 五段全过 = MiniOS 有了「运行时加载插件」的能力。 */

#include <stdio.h>
#include <dlfcn.h>

int main(void) {
    /* [1] 加载插件 */
    void *h = dlopen("/plugin.so", RTLD_NOW);
    if (!h) {
        printf("[1] dlopen failed: %s\n", dlerror());
        return 1;
    }
    printf("[1] plugin loaded\n");

    /* [2] dlsym 拿函数并调用（特征值 8+42=50 一眼可查） */
    int (*add42)(int) = (int (*)(int))dlsym(h, "plugin_add42");
    if (!add42) {
        printf("[2] dlsym failed: %s\n", dlerror());
        return 1;
    }
    int v = add42(8);
    printf("[2] plugin_add42(8) = %d %s\n", v, v == 50 ? "(ok)" : "(WRONG)");
    if (v != 50) return 1;

    /* [3] 第二个导出函数（字符串） */
    const char *(*tag)(void) = (const char *(*)(void))dlsym(h, "plugin_tag");
    printf("[3] plugin_tag = %s\n", tag ? tag() : "(dlsym failed)");

    /* [4] dlclose 卸载不崩 */
    dlclose(h);
    printf("[4] dlclose ok\n");

    /* [5] 错误路径：不存在的 .so 返回 NULL 且 dlerror 有信息 */
    void *bad = dlopen("/nosuch.so", RTLD_NOW);
    const char *err = dlerror();
    printf("[5] bad path -> %s, dlerror: %s\n",
           bad ? "non-NULL (WRONG)" : "NULL (ok)",
           err ? err : "(no message)");
    if (bad || !err) return 1;

    printf("dlopen works!\n");
    return 0;
}
