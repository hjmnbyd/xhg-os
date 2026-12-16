/* 探针：每步用 write() 直写（不经 stdio 缓冲），定位 dlopen 卡点 */
#include <unistd.h>
#include <dlfcn.h>
#include <string.h>
static void w(const char *s) { write(1, s, strlen(s)); }
static void wh(unsigned long v) {
    char buf[19] = "0x"; int i = 2;
    if (!v) buf[i++] = '0';
    char hex[17]; int n = 0;
    do { int d = v & 15; hex[n++] = d < 10 ? '0'+d : 'a'+d-10; v >>= 4; } while (v);
    while (n) buf[i++] = hex[--n];
    buf[i] = 0; w(buf);
}
int main(void) {
    w("P0: before dlopen\n");
    void *h = dlopen("/plugin.so", RTLD_NOW);
    w("P1: dlopen returned h="); wh((unsigned long)h); w("\n");
    if (!h) { w("P2: dlerror="); w(dlerror()); w("\n"); return 1; }
    int (*fn)(int) = (int(*)(int))dlsym(h, "plugin_add42");
    w("P3: dlsym fn="); wh((unsigned long)fn); w("\n");
    if (fn) { int r = fn(8); w("P4: fn(8)="); wh((unsigned long)r); w("\n"); }
    dlclose(h); w("P5: dlclose ok\n");
    return 0;
}
