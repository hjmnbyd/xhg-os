/* v1.32：dlopen 演示插件——编译成 .so 放裸盘 66000 号扇区，
 * 由 glibc_dlopen 运行时 dlopen("/plugin.so") 加载。
 * 导出两个函数：一个算术特征值、一个字符串标签，
 * 足够验证「加载 + 重定位 + 调用 + 卸载」全链路。 */

int plugin_add42(int x) {
    return x + 42;
}

const char *plugin_tag(void) {
    return "plugin-v1";
}
