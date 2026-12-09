/* ============================================================
 * MiniOS v1.0 — 内存盘文件系统
 * 文件存在内存里，数据块向 kmalloc 借。
 * v1.0：文件槽 8 → 32 个（磁盘目录同步扩到 32），
 * 文件名最长 11 字符。
 * ============================================================ */
#include "kernel.h"

#define MAX_FILES 32
#define NAME_LEN  12

struct file {
    char name[NAME_LEN];
    u32 size;
    char *data;
    int used;
    int sys;                        /* v1.8.1：系统核心文件，谁都不能删 */
};

static struct file files[MAX_FILES];

static int seq_cpy(char *dst, const char *src, int cap);

static void make_sys(const char *name, const char *text) {
    for (int i = 0; i < MAX_FILES; i++) {
        if (files[i].used) continue;
        u32 n = 0;
        while (text[n]) n++;
        files[i].data = kmalloc(n + 1);
        if (!files[i].data) return;
        for (u32 j = 0; j <= n; j++) files[i].data[j] = text[j];
        files[i].size = n;
        files[i].used = 1;
        files[i].sys = 1;
        seq_cpy(files[i].name, name, NAME_LEN);
        return;
    }
}

void fs_init(void) {
    for (int i = 0; i < MAX_FILES; i++)
        files[i].used = 0;
    /* 开机自带两份系统核心文件，只读、删不掉 */
    make_sys("kernel.img", "MiniOS v1.8 kernel image (system)");
    make_sys("boot.sys", "boot loader record (system)");
}

static int seq_eq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static int seq_cpy(char *dst, const char *src, int cap) {
    int i;
    for (i = 0; i < cap - 1 && src[i]; i++) dst[i] = src[i];
    dst[i] = 0;
    return i;                       /* 返回长度；被截断则 < 原长 */
}

static struct file *fs_lookup(const char *name) {
    for (int i = 0; i < MAX_FILES; i++)
        if (files[i].used && seq_eq(files[i].name, name))
            return &files[i];
    return 0;
}

int fs_write(const char *name, const char *text) {
    u32 n = 0;
    while (text[n]) n++;
    struct file *f = fs_lookup(name);
    if (!f) {
        for (int i = 0; i < MAX_FILES; i++)
            if (!files[i].used) { f = &files[i]; break; }
        if (!f) return -1;                       /* 文件槽满了 */
    } else {
        if (f->sys) return -3;                   /* v1.8.1：系统文件只读 */
        kfree(f->data);                          /* 覆盖旧内容 */
    }
    f->data = kmalloc(n + 1);
    if (!f->data) { f->used = 0; return -2; }    /* 内存不够 */
    for (u32 i = 0; i <= n; i++) f->data[i] = text[i];
    f->size = n;
    f->used = 1;
    f->sys = 0;
    seq_cpy(f->name, name, NAME_LEN);
    return 0;
}

const char *fs_read(const char *name) {
    struct file *f = fs_lookup(name);
    return f ? f->data : 0;
}

int fs_del(const char *name) {
    struct file *f = fs_lookup(name);
    if (!f) return -1;
    if (f->sys) return -2;                       /* v1.8.1：系统文件删不掉 */
    kfree(f->data);
    f->used = 0;
    return 0;
}

void fs_ls(void) {
    int any = 0;
    for (int i = 0; i < MAX_FILES; i++) {
        if (!files[i].used) continue;
        any = 1;
        printf("  %s%s  (%d B)\n", files[i].sys ? "[sys] " : "",
               files[i].name, files[i].size);
    }
    if (!any) printf("  (empty disk)\n");
}
