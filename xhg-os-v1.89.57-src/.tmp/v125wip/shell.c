/* ============================================================
 * MiniOS v0.8 — 两个任务 + 一堆新命令
 * 任务 A：shell，读一行、解析命令。
 *   v0.7：ls/write/read/del（内存盘）、run（从磁盘加载程序）、
 *         ↑/↓ 翻历史命令。
 *   v0.8：save/load（文件写进真磁盘，重启不丢）、
 *         spawn（现场造新任务）、script（批量执行脚本）、
 *         art（图形模式画 plasma 图案）。
 * 任务 B：心跳，每 5 秒报一次；收到信箱消息会念出来并回 ack。
 * 防插行：心跳打印前后调用 hb_print_begin/end。
 * ============================================================ */
#include "kernel.h"

/* ---- 输入行状态（防插行用） ---- */
char shell_line[128];
int  shell_len = 0;
static int at_prompt = 0;    /* 提示符正挂在屏幕上，但还没打字 */

/* ---- v1.8：语言 + 用户 ----
 * g_lang: 0=英文 1=中文；L() 按当前语言挑消息。
 * 用户：开机默认普通用户，su 输对密码变 root。
 * v1.24 起 root 密码改存「盐 + 迭代摘要」并落盘（见下方 pw_ 一族），
 * 不再是裸 SHA-256，改密码重启也不丢。 */
static int g_lang = 0;
static int is_root = 0;

/* ---- v1.24：口令加盐哈希 ----
 * 老做法（v1.8）：密码只存一个裸 SHA-256，写死在内核里，改了重启
 * 就丢；而且同一个密码摘要永远一样——拿到摘要就能拿彩虹表反查。
 * 新做法：第二块盘 LBA 40000 存一条记录：16 字节随机盐 +
 * sha256(盐||密码) 再迭代 5000 轮的摘要。
 *   盐随机      → 同一个密码每次改完摘要都不一样，彩虹表作废；
 *   迭代 5000 轮 → 想暴力试密码，每试一次都要算 5000 轮哈希。 */
#define PW_LBA      40000
#define PW_ITER     5000
#define PW_MAGIC    0x57504D4DUL        /* "MMPW" 小端 */

struct pw_rec {
    u32 magic;
    u32 iter;
    u8  salt[16];
    u8  hash[32];
    u8  pad[512 - 4 - 4 - 16 - 32];
};
static struct pw_rec pwrec;

static int str_len8(const char *s);   /* 定义在下面，这里先打个招呼 */
static const char *L(const char *en, const char *cn);

static u64 rdtsc(void) {
    u32 lo, hi;
    asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((u64)hi << 32) | lo;
}

/* 造盐：时间戳计数器 + 系统滴答搅在一起。开机到改密码之间敲了
 * 多久键盘本身就是猜不到的抖动，教学系统这样够用 */
static void pw_make_salt(u8 salt[16]) {
    u64 t = rdtsc();
    for (int i = 0; i < 16; i += 8) {
        asm volatile("pause");          /* 拉开两次取数的时间差 */
        t ^= rdtsc() + (u64)sys_ticks * 0x9E3779B97F4A7C15ULL;
        t *= 0x9E3779B97F4A7C15ULL;     /* 黄金比例常数搅散位型 */
        for (int b = 0; b < 8; b++) salt[i + b] = (u8)(t >> (b * 8));
    }
}

/* 摘要 = sha256(盐||密码)，之后每轮拿上一轮摘要拼盐再哈希一遍 */
static void pw_hash(const char *pw, const u8 salt[16], u32 iter, u8 out[32]) {
    u8 buf[64];
    u8 d[32];
    int plen = str_len8(pw);
    for (int i = 0; i < 16; i++) buf[i] = salt[i];
    for (int i = 0; i < plen; i++) buf[16 + i] = pw[i];
    sha256(buf, 16 + plen, d);
    for (u32 r = 1; r < iter; r++) {
        for (int i = 0; i < 32; i++) buf[i] = d[i];
        for (int i = 0; i < 16; i++) buf[32 + i] = salt[i];
        sha256(buf, 48, d);
    }
    for (int i = 0; i < 32; i++) out[i] = d[i];
}

static void pw_save(void) {
    if (ata2_write_sectors(PW_LBA, 1, (u8 *)&pwrec))
        printf("%s", L("passwd: save to disk failed\n",
                       "密码写盘失败（本次开机内仍有效）\n"));
}

/* 开机先读盘上的密码记录；没有（第一次开机）就造盐把默认密码
 * minios 存进去——从此改密码重启也记得住 */
static void pw_load(void) {
    if (ata2_read_sectors(PW_LBA, 1, (u8 *)&pwrec) == 0 &&
        pwrec.magic == PW_MAGIC && pwrec.iter >= 1 && pwrec.iter <= 100000)
        return;
    pwrec.magic = PW_MAGIC;
    pwrec.iter = PW_ITER;
    pw_make_salt(pwrec.salt);
    pw_hash("minios", pwrec.salt, pwrec.iter, pwrec.hash);
    pw_save();
}

static const char *L(const char *en, const char *cn) {
    return g_lang ? cn : en;
}

static void print_prompt(void) {
    console_set_color(0x0E);
    console_puts(L("mini> ", "迷你> "));
    console_set_color(0x0F);
}

/* ---- v1.9 拼音输入（IME）----
 * py_on 开着时：字母进拼音缓冲，空格查候选，数字选字，
 * 选中的汉字按 UTF-8 插进命令行；没拼完就按回车，字母原样交上去。 */
static int py_on = 0;
static char py_buf[10];          /* 正在拼的音节（小写字母） */
static int py_len = 0;
static int py_cand = 0;          /* 屏上挂着候选 */
static const char *py_hits = 0;  /* 当前候选串（UTF-8） */
static int py_w = 3;             /* v1.11：候选宽度，单字 3 字节，词组 6 字节 */

/* 重画提示符 + 已敲的行 + 正在拼的字母 */
static void py_redraw(int len) {
    print_prompt();
    for (int i = 0; i < len; i++) console_putc(shell_line[i]);
    for (int i = 0; i < py_len; i++) console_putc(py_buf[i]);
}

/* 空格后：另起一行列候选，再把输入行请回台上（跟 Tab 补全一个套路）。
   v1.11：候选按 py_w 字节一步（单字 3、词组 6） */
static void py_show_cands(int len) {
    console_putc('\n');
    const char *c = py_hits;
    int idx = 1;
    while (*c) {
        printf("%d", idx);
        for (int i = 0; i < py_w && c[i]; i++) console_putc(c[i]);
        printf(" ");
        c += py_w; idx++;
    }
    console_putc('\n');
    py_redraw(len);
}

/* 数字选字：擦掉屏上的拼音字母，把候选（py_w 字节）插进行缓冲，回新长度 */
static int py_pick(int n, int len) {
    const char *c = py_hits;
    int idx = 1;
    while (*c && idx < n) { c += py_w; idx++; }
    if (!*c || idx != n) return len;   /* 没这个号：不动 */
    for (int i = 0; i < py_len; i++) {
        console_putc('\b'); console_putc(' '); console_putc('\b');
    }
    py_len = 0; py_cand = 0; py_hits = 0;
    if (len + py_w <= 127) {
        for (int i = 0; i < py_w; i++) { shell_line[len] = c[i]; len++; console_putc(c[i]); }
        shell_line[len] = 0;
        shell_len = len;
    }
    return len;
}

/* 没拼完就按了别的键：字母原样进命令行 */
static int py_flush(int len) {
    for (int i = 0; i < py_len && len < 127; i++) shell_line[len++] = py_buf[i];
    shell_line[len] = 0;
    shell_len = len;
    py_len = 0; py_cand = 0; py_hits = 0;
    return len;
}

static int user_is_root(void) { return is_root; }

/* 密码输入：不回显，打星号，回车结束 */
static void read_password(char *buf, int max) {
    int n = 0;
    for (;;) {
        int c = kbd_getchar();
        if (c < 0) { asm volatile("hlt"); continue; }
        if (c == '\n') { console_putc('\n'); buf[n] = 0; return; }
        if (c == '\b') {
            if (n) { n--; console_puts("\b \b"); }
            continue;
        }
        if (n < max - 1) { buf[n++] = (char)c; console_putc('*'); }
    }
}

static int str_len8(const char *s) {
    int n = 0;
    while (s[n]) n++;
    return n;
}

static int pw_check(const char *pw) {
    u8 d[32];
    pw_hash(pw, pwrec.salt, pwrec.iter, d);
    for (int i = 0; i < 32; i++)
        if (d[i] != pwrec.hash[i]) return 0;
    return 1;
}

/* ============================================================
 * v1.24 — install：把 ELF 登记成可运行命令（安装软件器）
 * 源可以是裸盘 LBA（数字）或 MFS 文件（'/' 开头）。
 * 拷到第二块盘的固定槽位 + 登记表落盘，重启后清单还在；
 * 运行时敲名字，走现成的 elf_load_disk 流式装载 + 兼容层。
 *   登记表：disk2 LBA 41000（1 扇区，8 条）
 *   槽位：  disk2 LBA 42000 起，每槽 1600 扇区（800KB，
 *           装得下 ~790KB 的 glibc 静态程序），共 8 槽
 * ============================================================ */
static int str_eq(const char *a, const char *b);    /* 定义在下面 */
static int atoi_simple(const char *s);
static const char *cmd_tab[];                        /* Tab 补全用的命令表 */
#define INSTREG_LBA   41000
#define INST_SLOT0    42000
#define INST_SLOT_SEC 1600
#define INST_MAX      8
#define INST_MAGIC    0x4C4C4149UL        /* "IALL" 小端 */

struct inst_rec {
    u32 magic;
    char name[16];
    u32 lba;
    u32 size;                             /* 字节 */
    u8  pad[64 - 4 - 16 - 4 - 4];         /* 补到 64 字节：8 条正好一扇区，
                                             整扇区读写不再越界踩邻居（曾把 pwrec 冲零） */
};

static struct inst_rec inst_recs[INST_MAX];
static int inst_loaded = 0;

/* 手抄一份 ELF 头布局（elf.c 里那份是 static 的） */
struct inst_ehdr {
    u8  ident[16]; u16 type, machine; u32 version;
    u64 entry, phoff, shoff; u32 flags;
    u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
} __attribute__((packed));
struct inst_phdr {
    u32 type, flags;
    u64 offset, vaddr, paddr, filesz, memsz, align;
} __attribute__((packed));

static void inst_load(void) {
    if (inst_loaded) return;
    inst_loaded = 1;
    for (int i = 0; i < INST_MAX; i++) inst_recs[i].magic = 0;
    if (ata2_read_sectors(INSTREG_LBA, 1, (u8 *)inst_recs)) return;
    if (inst_recs[0].magic != INST_MAGIC)          /* 空盘/旧数据，当没有 */
        for (int i = 0; i < INST_MAX; i++) inst_recs[i].magic = 0;
}

static int inst_save(void) {
    return ata2_write_sectors(INSTREG_LBA, 1, (u8 *)inst_recs);
}

/* 名字 → 槽位 LBA；没登记过返回 0 */
static u32 inst_lookup(const char *name) {
    inst_load();
    for (int i = 0; i < INST_MAX; i++)
        if (inst_recs[i].magic == INST_MAGIC && str_eq(inst_recs[i].name, name))
            return inst_recs[i].lba;
    return 0;
}

/* 从 LBA 头部估 ELF 文件大小（节表尾和各段文件尾取最大），0 = 不是 ELF */
static u32 inst_elf_size(u32 lba) {
    static u8 hdr[2048];
    if (ata_read_sectors(lba, 4, hdr)) return 0;
    const struct inst_ehdr *eh = (const struct inst_ehdr *)hdr;
    if (eh->ident[0] != 0x7F || eh->ident[1] != 'E' ||
        eh->ident[2] != 'L'  || eh->ident[3] != 'F') return 0;
    u64 end = eh->shoff + (u64)eh->shnum * eh->shentsize;
    const u8 *p = hdr + eh->phoff;
    for (int i = 0; i < eh->phnum; i++, p += eh->phentsize) {
        const struct inst_phdr *ph = (const struct inst_phdr *)p;
        if (ph->type == 1 && ph->offset + ph->filesz > end)
            end = ph->offset + ph->filesz;
    }
    if (end < 512 || end > (u64)INST_SLOT_SEC * 512) return 0;
    return (u32)((end + 511) / 512 * 512);
}

static void inst_list(void) {
    inst_load();
    int n = 0;
    for (int i = 0; i < INST_MAX; i++)
        if (inst_recs[i].magic == INST_MAGIC) {
            printf("  %-16s %d bytes (slot %d, LBA %d)\n",
                   inst_recs[i].name, (int)inst_recs[i].size, i, (int)inst_recs[i].lba);
            n++;
        }
    if (!n) printf("  (nothing installed yet)\n");
}

static void install_cmd(const char *src, const char *name) {
    if (!src || !src[0] || !name || !name[0]) {
        printf("usage: install <lba | /mfs/file> <name>\n");
        printf("       install list\n");
        return;
    }
    if (str_eq(src, "list")) { inst_list(); return; }
    if (str_len8(name) >= 16) { printf("install: name too long (max 15)\n"); return; }
    for (int i = 0; cmd_tab[i]; i++)
        if (str_eq(cmd_tab[i], name)) {
            printf("install: '%s' is a built-in command\n", name);
            return;
        }

    inst_load();
    int slot = -1;
    for (int i = 0; i < INST_MAX; i++) {
        if (inst_recs[i].magic == INST_MAGIC && str_eq(inst_recs[i].name, name)) {
            slot = i;                        /* 同名重装，覆盖旧槽 */
            break;
        }
        if (slot < 0 && inst_recs[i].magic != INST_MAGIC) slot = i;
    }
    if (slot < 0) { printf("install: no free slots (max %d)\n", INST_MAX); return; }

    u32 dst = INST_SLOT0 + (u32)slot * INST_SLOT_SEC;
    u32 size = 0;
    static u8 bounce[32 * 512];              /* 16KB 搬运缓冲 */

    if (src[0] == '/') {
        /* MFS 源：按 inode 分块读出，写进槽位 */
        int ino = mfs_vfs_lookup(src);
        if (ino < 0) { printf("install: no such file %s\n", src); return; }
        int vsz = mfs_vsize(ino);
        if (vsz <= 0) { printf("install: %s is not a file\n", src); return; }
        if (vsz > INST_SLOT_SEC * 512) { printf("install: too big for slot\n"); return; }
        size = (u32)vsz;
        u32 done = 0;
        while (done < size) {
            u32 n = size - done;
            if (n > sizeof(bounce)) n = sizeof(bounce);
            if (mfs_vread(ino, done, bounce, n) != (int)n) {
                printf("install: read failed at %d\n", (int)done);
                return;
            }
            u32 pad = (n + 511) / 512 * 512;          /* 补零到整扇区 */
            for (u32 k = n; k < pad; k++) bounce[k] = 0;
            if (ata2_write_sectors(dst + done / 512, pad / 512, bounce)) {
                printf("install: write error\n");
                return;
            }
            done += pad;
        }
    } else {
        /* 裸盘 LBA 源：数字开头，从现成槽位拷 */
        int all_digit = 1;
        for (const char *p = src; *p; p++)
            if (*p < '0' || *p > '9') { all_digit = 0; break; }
        if (!all_digit) { printf("install: source must be an LBA number or /mfs/path\n"); return; }
        u32 slba = atoi_simple(src);
        if (!slba) { printf("install: bad LBA\n"); return; }
        size = inst_elf_size(slba);
        if (!size) { printf("install: no ELF found at LBA %d\n", (int)slba); return; }
        u32 done = 0;
        while (done < size) {
            u32 n = size - done;
            if (n > sizeof(bounce)) n = sizeof(bounce);
            if (ata_read_sectors(slba + done / 512, n / 512, bounce)) {
                printf("install: read error at LBA %d\n", (int)(slba + done / 512));
                return;
            }
            if (ata2_write_sectors(dst + done / 512, n / 512, bounce)) {
                printf("install: write error\n");
                return;
            }
            done += n;
        }
    }

    /* 覆盖重装时先抹掉旧记录再写新的 */
    for (int i = 0; i < INST_MAX; i++)
        if (inst_recs[i].magic == INST_MAGIC && str_eq(inst_recs[i].name, name))
            inst_recs[i].magic = 0;
    inst_recs[slot].magic = INST_MAGIC;
    int j;
    for (j = 0; name[j]; j++) inst_recs[slot].name[j] = name[j];
    inst_recs[slot].name[j] = 0;
    inst_recs[slot].lba = dst;
    inst_recs[slot].size = size;
    if (inst_save()) { printf("install: registry save failed\n"); return; }
    printf("install: '%s' ready (%d bytes, slot %d LBA %d) - type '%s' to run\n",
           name, (int)size, slot, (int)dst, name);
}


/* 别的任务要打印了：台上有人或光标在行中间，就先另起一行 */
void hb_print_begin(void) {
    if (shell_len > 0 || at_prompt || console_midrow()) console_putc('\n');
}

/* 打印完了：把提示符和半行原样请回台上 */
void hb_print_end(void) {
    if (shell_len > 0) {
        print_prompt();
        for (int i = 0; i < shell_len; i++)
            console_putc(shell_line[i]);
    } else if (at_prompt) {
        print_prompt();
    }
}

static int str_eq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

/* 把行拆成命令词 + 参数（原地改，返回参数指针或 0） */
static char *split_arg(char *line) {
    while (*line && *line != ' ') line++;
    if (!*line) return 0;
    *line = 0;
    return line + 1;
}

static int atoi_simple(const char *s) {
    int v = 0;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; }
    return v;
}

/* alloc/free 登记表 */
static void *ptrs[8];

/* ---- 程序加载：内核借给程序的功能表 ---- */
/* notify：后台任务安全打印（借用心跳的防插行套路） */
static void kapi_notify(const char *s) {
    sched_hold(1);
    hb_print_begin();
    printf("[app] %s\n", s);
    hb_print_end();
    sched_hold(0);
}

/* sleep：睡够 n 个 tick，期间让出 CPU（hlt 等中断） */
static void kapi_sleep(u32 ticks) {
    u32 start = sys_ticks;
    while (sys_ticks - start < ticks)
        asm volatile("hlt");
}

/* v1.0：程序也能看系统时间 */
static u32 kapi_ticks(void) { return sys_ticks; }

static struct kapi kapi = {
    printf, console_set_color,
    fs_write, fs_read, sched_spawn,
    kapi_notify, kapi_sleep,
    fs_del, mbox_send, mbox_recv, kapi_ticks
};

/* ---- 磁盘持久化：LBA 63 起放目录（2 扇区），文件数据从 LBA 96 开始 ----
 * v1.0：目录 32 条目 x 20 字节 = 640 B（占 LBA 63-64）。
 * 第 i 个文件占 LBA 96 + i*128 起的 128 个扇区（64KB 上限）。 */
#define DIR_LBA    63
#define DIR_SECT   2
#define FILE_LBA   96
#define FILE_SECT  128
#define DIRENT_LEN 20
#define DIRENT_MAX 32

static u8 dirbuf[DIR_SECT * 512];
static u8 filebuf[FILE_SECT * 512];

static void put_u32(u8 *p, u32 v) {
    p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24;
}
static u32 get_u32(const u8 *p) {
    return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static void save_cmd(char *name) {
    const char *data = fs_read(name);
    if (!data) { printf("save: no such file in memory\n"); return; }
    u32 n = 0;
    while (data[n]) n++;
    if (n > FILE_SECT * 512 - 1) { printf("save: file too big (64KB max)\n"); return; }
    if (ata_read_sectors(DIR_LBA, DIR_SECT, dirbuf)) { printf("save: disk error\n"); return; }
    int match = -1, empty = -1;
    for (int i = 0; i < DIRENT_MAX; i++) {
        const char *e = (const char *)dirbuf + i * DIRENT_LEN;
        if (str_eq(e, name)) { match = i; break; }   /* 覆盖同名 */
        if (e[0] == 0 && empty < 0) empty = i;
    }
    int slot = match >= 0 ? match : empty;
    if (slot < 0) { printf("save: disk directory full\n"); return; }
    for (u32 i = 0; i <= n; i++) filebuf[i] = data[i];
    for (u32 i = n + 1; i < FILE_SECT * 512; i++) filebuf[i] = 0;
    u32 lba = FILE_LBA + (u32)slot * FILE_SECT;
    if (ata_write_sectors(lba, FILE_SECT, filebuf)) { printf("save: write error\n"); return; }
    u8 *e = dirbuf + slot * DIRENT_LEN;
    int k = 0;
    for (; k < 11 && name[k]; k++) e[k] = name[k];
    e[k] = 0;
    put_u32(e + 12, n);
    put_u32(e + 16, lba);
    if (ata_write_sectors(DIR_LBA, DIR_SECT, dirbuf)) { printf("save: dir write error\n"); return; }
    printf("saved to disk: %s (%d B) at LBA %d\n", name, n, lba);
}

static void load_cmd(char *name) {
    if (ata_read_sectors(DIR_LBA, DIR_SECT, dirbuf)) { printf("load: disk error\n"); return; }
    for (int i = 0; i < DIRENT_MAX; i++) {
        u8 *e = dirbuf + i * DIRENT_LEN;
        if (e[0] && str_eq((const char *)e, name)) {
            u32 size = get_u32(e + 12);
            u32 lba = get_u32(e + 16);
            if (ata_read_sectors(lba, FILE_SECT, filebuf)) { printf("load: read error\n"); return; }
            filebuf[size] = 0;
            int r = fs_write(name, (const char *)filebuf);
            if (r == 0) printf("loaded from disk: %s (%d B)\n", name, size);
            else if (r == -1) printf("load: memory fs full\n");
            else if (r == -3) printf("load: system file is read-only\n");
            else printf("load: out of memory\n");
            return;
        }
    }
    printf("load: not found on disk\n");
}

/* ---- 动态任务：计数器，每 2 秒报一次数 ---- */
static void task_counter(void) {
    int n = 0;
    u32 last = sys_ticks;
    for (;;) {
        if (sys_ticks - last >= 200) {
            last = sys_ticks;
            sched_hold(1);               /* 打印关键区，防回显插队 */
            hb_print_begin();
            printf("[c] counter: %d\n", ++n);
            hb_print_end();
            sched_hold(0);
        } else {
            asm volatile("hlt");
        }
    }
}

/* ---- 图形 art：plasma 连续帧动画（v0.9） ----
 * 两个环系中心在屏幕上游走、撞墙反弹。
 * 优化：每帧先算好行列平方表（中心平方只算一遍），
 * 像素循环只剩加法。v1.23 起画在 gfx 高分屏上（逻辑坐标）。
 * 任意键退出，20 秒超时自动退。 */
static u8 col1[GFX_MAX_W], col2[GFX_MAX_W], row1[GFX_MAX_H], row2[GFX_MAX_H];  /* BSS，不占内核体积 */
static int art_px = 80, art_py = 100, art_pdx = 3, art_pdy = 2;  /* 游走中心（art1 续位用） */

/* 画一帧 plasma：中心 (cx,cy) */
static void art_frame(int cx, int cy) {
    /* 行列平方表：每帧只算一次 */
    for (int x = 0; x < gfx_w; x++) {
        int d = x - cx;       col1[x] = (u8)((d * d) >> 5);
        d = gfx_w - 1 - x - cx; col2[x] = (u8)((d * d) >> 5);
    }
    for (int y = 0; y < gfx_h; y++)
        row1[y] = row2[y] = (u8)(((y - cy) * (y - cy)) >> 5);
    /* 像素循环：只做加法 */
    for (int y = 0; y < gfx_h; y++) {
        u8 r1 = row1[y], r2 = row2[y];
        for (int x = 0; x < gfx_w; x++)
            gfx_putpixel(x, y, (u8)((col1[x] + r1 + col2[x] + r2) >> 5));
    }
}

/* art1：画单帧就走，中心位置跨调用延续（截屏/调试用） */
static void art_once(void) {
    art_px += art_pdx; art_py += art_pdy;
    if (art_px < 20 || art_px > gfx_w - 21) { art_pdx = -art_pdx; art_px += 2 * art_pdx; }
    if (art_py < 20 || art_py > gfx_h - 21) { art_pdy = -art_pdy; art_py += 2 * art_pdy; }
    art_frame(art_px, art_py);
}

static void art_run(void) {
    int cx = gfx_w / 4, cy = gfx_h / 2, dx = 3, dy = 2;
    u32 start = sys_ticks;

    console_hold(1);                 /* 动画期间别让心跳糊字 */
    while (sys_ticks - start < 2000) {
        /* 中心游走，撞墙反弹 */
        cx += dx; cy += dy;
        if (cx < 20 || cx > gfx_w - 21) { dx = -dx; cx += 2 * dx; }
        if (cy < 20 || cy > gfx_h - 21) { dy = -dy; cy += 2 * dy; }
        art_frame(cx, cy);
        if (kbd_getchar() >= 0) break;   /* 任意键退出 */
    }
    console_hold(0);
    console_clear();
}

/* v1.1：用户程序 exit 后的 ring 0 落脚点（sys.c 改写 iret 帧跳到这） */
void user_resume(void) {
    printf("app exited, code %d\n", user_exit_code);
}

static int script_depth = 0;   /* 脚本套脚本防递归 */

/* ---- v1.1 管道：左命令的输出接给右命令 ----
 * 左边跑的时候打印被「接住」不画屏，右边从 pipe_in 里读。 */
static char pipe_buf[512];
static const char *pipe_in = 0;

static void exec_line(char *line);

static void run_cmd(char *line) {
    if (line[0] == 0) return;
    char *arg = split_arg(line);

    if (str_eq(line, "help")) {
        if (g_lang) {
            printf("命令：help clear echo uptime ticks tasks\n");
            printf("　　　mem alloc <n> free <i> send recv（内存/信箱）\n");
            printf("　　　ls write read del run save load（文件）\n");
            printf("　　　script spawn kill prio art（任务/动画）\n");
            printf("　　　count grep（管道：命令 | 命令）\n");
            printf("　　　ls2 put2 get2（第二块盘）\n");
            printf("　　　mfs mls mcat mwrite mmkdir mrm（磁盘文件系统，重启还在）\n");
            printf("　　　net dhcp ping ping6 dns <name>（网络）\n");
            printf("　　　ip <a.b.c.d> nat say（路由/聊天）\n");
            printf("　　　web <网址>（文本浏览器）\n");
            printf("　　　linux（跑 Linux 程序：兼容层已开）\n");
            printf("　　　linux2（跑 glibc 编译的 C 程序）\n");
            printf("　　　linux3（glibc 交互程序：能打字回答）\n");
            printf("　　　linux4（glibc 进程演示：fork/exec/wait/kill）\n");
            printf("　　　linux5（glibc 文件演示：fopen 读写 MFS）\n");
            printf("　　　linux6（动态链接演示：ld.so 现场找库链接）\n");
            printf("　　　linux7（glibc 网络演示：socket 真上网）\n");
            printf("　　　linux8（glibc 管道演示：pipe/fork/dup2/exec）\n");
            printf("　　　busybox <工具> [参数]（多合一工具箱，如 busybox ls /）\n");
            printf("　　　linux10（glibc 文件操作演示：mkdir/rename/readdir）\n");
            printf("　　　web <url>（文本浏览器）\n");
            printf("　　　wget <url> <file>（下载文件存盘）\n");
            printf("　　　install <lba|/文件> <名字>（装成命令）\n");
            printf("　　　desktop（桌面）lang <cn|en>（语言）\n");
            printf("　　　py（拼音输入：空格出候选，数字选字）\n");
            printf("　　　whoami su exit passwd pwinfo（用户）/root\n");
            printf("要 root 的命令：save put2 wpoke passwd\n");
            printf("系统文件（[sys]）只读、删不掉；普通文件人人能删\n");
        } else {
            printf("commands: help clear echo uptime ticks tasks\n");
            printf("          mem alloc <n> free <i> send <t> recv\n");
            printf("          ls write <f> <t> read <f> del <f> run\n");
            printf("          save <f> load <f> script <f> spawn art\n");
            printf("          kill <n> prio <n> <1-5> wpoke\n");
            printf("          count grep (pipe: cmd | cmd)\n");
            printf("          ls2 put2 <f> get2 <f> (2nd disk)\n");
            printf("          mfs mls mcat mwrite mmkdir mrm (disk fs, survives reboot)\n");
            printf("          net dhcp ping ping6 dns <name> (network)\n");
            printf("          ip <a.b.c.d> nat (router)\n");
            printf("          say <message> (chat over NAT)\n");
            printf("          web <url> (text web browser)\n");
            printf("          wget <url> <file> (download to MFS)\n");
            printf("          install <lba|/file> <name> (register a command)\n");
            printf("          linux (run a real Linux ELF)\n");
            printf("          linux2 (run a glibc-compiled C program)\n");
            printf("          linux3 (glibc interactive: type your name)\n");
            printf("          linux4 (glibc processes: fork/exec/wait/kill)\n");
            printf("          linux5 (glibc files: fopen on MFS)\n");
            printf("          linux6 (dynamic linking: ld.so at work)\n");
            printf("          linux7 (glibc networking: real sockets)\n");
            printf("          linux8 (glibc pipes: pipe/fork/dup2/exec)\n");
            printf("          busybox <applet> [args] (multi-tool, e.g. busybox ls /)\n");
            printf("          linux10 (glibc file ops: mkdir/rename/readdir)\n");
            printf("          desktop (antiX-style GUI)\n");
            printf("          py (pinyin input: space=candidates, digit=pick)\n");
            printf("          lang <cn|en> whoami su exit passwd pwinfo\n");
            printf("          root only: save put2 wpoke passwd\n");
            printf("          [sys] files read-only; normal files deletable by all\n");
        }
    } else if (str_eq(line, "clear")) {
        console_clear();
    } else if (str_eq(line, "uptime")) {
        u32 cs = sys_ticks % 100;
        printf(L("uptime: %d.%d%d s\n", "开机：%d.%d%d 秒\n"), sys_ticks / 100, cs / 10, cs % 10);
    } else if (str_eq(line, "ticks")) {
        printf(L("ticks: %d (100 per second)\n", "心跳：%d（每秒 100 下）\n"), sys_ticks);
    } else if (str_eq(line, "tasks")) {
        sched_list();
    } else if (str_eq(line, "mem")) {
        u32 total, used, free_;
        mem_stats(&total, &used, &free_);
        printf(L("mem: total %d B, used %d B, free %d B\n", "内存：共 %d 字节，用了 %d，剩 %d\n"), total, used, free_);
    } else if (str_eq(line, "alloc")) {
        if (!arg || !arg[0]) { printf("%s", L("usage: alloc <bytes>\n", "用法：alloc <字节数>\n")); return; }
        int n = atoi_simple(arg);
        void *p = kmalloc((u32)n);
        if (!p) { printf("%s", L("alloc: out of memory\n", "内存不够了\n")); return; }
        for (int i = 0; i < 8; i++) {
            if (!ptrs[i]) {
                ptrs[i] = p;
                printf(L("alloc: block %d at %x (%d B)\n", "分到第 %d 块，地址 %x（%d 字节）\n"), i, (u64)p, n);
                return;
            }
        }
        kfree(p);
        printf("%s", L("alloc: table full, block returned\n", "登记表满了，还了回去\n"));
    } else if (str_eq(line, "free")) {
        if (!arg || !arg[0]) { printf("%s", L("usage: free <block#>\n", "用法：free <块号>\n")); return; }
        int i = atoi_simple(arg);
        if (i < 0 || i >= 8 || !ptrs[i]) { printf("%s", L("free: no such block\n", "没这块\n")); return; }
        kfree(ptrs[i]);
        ptrs[i] = 0;
        printf(L("free: block %d released\n", "第 %d 块还了\n"), i);
    } else if (str_eq(line, "send")) {
        if (!arg || !arg[0]) { printf("usage: send <text>\n"); return; }
        if (mbox_send(BOX_HB, arg) == 0)
            printf("sent to heartbeat\n");
        else
            printf("mailbox full\n");
    } else if (str_eq(line, "recv")) {
        char m[MSG_LEN];
        int any = 0;
        while (mbox_recv(BOX_SH, m) == 0) {
            any = 1;
            printf("[b] said: %s\n", m);
        }
        if (!any) printf("mailbox empty\n");
    } else if (str_eq(line, "ls")) {
        fs_ls();
    } else if (str_eq(line, "write")) {
        /* v1.1：管道来料时，文件内容直接用上一棒的输出 */
        char *text;
        if (pipe_in) {
            text = (char *)pipe_in;
        } else {
            if (!arg || !arg[0]) { printf("usage: write <name> <text>\n"); return; }
            text = split_arg(arg);          /* arg 变成文件名 */
            if (!text || !text[0]) { printf("usage: write <name> <text>\n"); return; }
        }
        int r = fs_write(arg, text);
        if (r == 0) {
            u32 n = 0;
            while (text[n]) n++;
            printf("saved: %s (%d B)\n", arg, n);
        }
        else if (r == -1) printf("write: disk full (32 files max)\n");
        else if (r == -3) printf("%s", L("write: system file is read-only\n",
                                         "系统文件是只读的\n"));
        else printf("write: out of memory\n");
    } else if (str_eq(line, "read")) {
        if (!arg || !arg[0]) { printf("usage: read <name>\n"); return; }
        const char *data = fs_read(arg);
        if (!data) { printf("read: no such file\n"); return; }
        printf("%s\n", data);
    } else if (str_eq(line, "del")) {
        /* v1.8.1：普通文件人人能删，系统核心文件谁都不能删 */
        if (!arg || !arg[0]) { printf("usage: del <name>\n"); return; }
        int r = fs_del(arg);
        if (r == 0) printf("deleted: %s\n", arg);
        else if (r == -2) printf("%s", L("del: system file, protected\n",
                                         "系统文件不能删\n"));
        else printf("del: no such file\n");
    } else if (str_eq(line, "run")) {
        void *buf = kmalloc(PROG_SECT * 512);
        if (!buf) { printf("run: no memory\n"); return; }
        if (ata_read_sectors(PROG_LBA, PROG_SECT, buf)) {
            printf("run: disk read error\n");
            kfree(buf);
            return;
        }
        for (u32 i = 0; i < PROG_SECT * 512; i++)
            ((u8 *)PROG_ADDR)[i] = ((u8 *)buf)[i];
        kfree(buf);
        printf("loading app from disk...\n");
        int ret = ((int (*)(void *))PROG_ADDR)(&kapi);
        printf("app returned %d\n", ret);
    } else if (str_eq(line, "run3")) {
        /* v1.1：ELF 用户程序，降级到 ring 3 跑，exit 系统调用回来 */
        void *buf = kmalloc(USER_PROG_SECT * 512);
        if (!buf) { printf("run3: no memory\n"); return; }
        if (ata_read_sectors(USER_PROG_LBA, USER_PROG_SECT, buf)) {
            printf("run3: disk read error\n");
            kfree(buf);
            return;
        }
        u64 entry = elf_load(buf);
        kfree(buf);
        if (!entry) { printf("run3: bad or unsupported ELF\n"); return; }
        printf("loading user program (ring 3)...\n");
        enter_user(entry, USER_STACK_TOP);   /* exit 时 iret 回到下一行 */
        return;
    } else if (str_eq(line, "linux")) {
        /* v1.12：跑真正的 Linux 静态 ELF（syscall 指令 + 兼容层翻译官）。
           程序还是那个能在真 Linux 上直接跑的程序，只是系统调用
           被翻译官接住，翻成 MiniOS 的服务。 */
        void *buf = kmalloc(USER_PROG_SECT * 512);
        if (!buf) { printf("linux: no memory\n"); return; }
        if (ata_read_sectors(LINUX_PROG_LBA, USER_PROG_SECT, buf)) {
            printf("linux: disk read error\n");
            kfree(buf);
            return;
        }
        u64 entry = elf_load(buf);
        kfree(buf);
        if (!entry) { printf("linux: bad or unsupported ELF\n"); return; }
        printf("loading Linux program (compat layer on)...\n");
        enter_user(entry, USER_STACK_TOP);   /* exit 时经翻译官回到下一行 */
        return;
    } else if (str_eq(line, "linux2")) {
        /* v1.13：跑 gcc 编译的 glibc 静态 C 程序（真·glibc！）。
           程序 700KB+，堆装不下，走流式装载边读盘边装；
           glibc 启动要 brk（堆）+ arch_prctl（TLS）+ auxv 栈，
           翻译官 v1.13 都接住了。 */
        u64 entry = elf_load_disk(LINUX_PROG2_LBA);
        if (!entry) { printf("linux2: bad or unsupported ELF\n"); return; }
        printf("loading glibc program (compat layer v1.13)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linux3")) {
        /* v1.17：兼容层第三级验收——glibc 交互程序。
           新增：真 mmap（大块内存）、read(0) 键盘输入、
           uname/getpid/clock_gettime 等一批系统调用。 */
        u64 entry = elf_load_disk(LINUX_PROG3_LBA);
        if (!entry) { printf("linux3: bad or unsupported ELF\n"); return; }
        printf("loading glibc interactive program (compat layer v1.17)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linux4")) {
        /* v1.18：进程家族验收——glibc 程序里 fork/exec/wait/kill。
           fork 出的子进程有独立页表和内核栈，调度器按进程切换；
           wait 阻塞等子进程，kill 发致命信号了断。 */
        u64 entry = elf_load_disk(LINUX_PROG4_LBA);
        if (!entry) { printf("linux4: bad or unsupported ELF\n"); return; }
        printf("loading glibc process demo (fork/exec/wait/signal)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linux5")) {
        /* v1.19：fd/VFS 验收——glibc 程序里 fopen/fprintf/fgets。
           程序以为在跟 Linux 内核要文件，翻译官把 open/read/write
           翻成 MiniOS 的 fd 表 + VFS + MFS 磁盘文件系统。 */
        u64 entry = elf_load_disk(LINUX_PROG5_LBA);
        if (!entry) { printf("linux5: bad or unsupported ELF\n"); return; }
        printf("loading glibc file demo (fd/VFS)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linux6")) {
        /* v1.20：动态链接验收——跑 gcc 默认编译（不加 -static）的
           glibc 程序。内核只装主程序，然后装 ld.so 并跳进去：
           找 libc.so.6、打重定位补丁、填 GOT 全是 ld.so 自己干的，
           内核只负责把它的 open/mmap/pread 翻译到 VFS 和裸盘文件。 */
        u64 entry = elf_load_disk(LINUX_PROGDYN_LBA);
        if (!entry) { printf("linux6: bad or unsupported ELF\n"); return; }
        if (!elf_has_interp) {
            printf("linux6: not a dynamic ELF (no PT_INTERP)\n");
            return;
        }
        printf("interp: %s\n", elf_interp_path);
        u64 ientry = elf_load_interp(RAW_LD_LBA, INTERP_BASE);
        if (!ientry) { printf("linux6: interp load failed\n"); return; }
        linux_prog_entry = entry;          /* AT_ENTRY 仍指主程序 */
        linux_interp_base = INTERP_BASE;   /* AT_BASE 告诉 ld.so 自己在哪 */
        printf("loading dynamic glibc program (ld.so does the linking)...\n");
        linux_exec(ientry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linux7")) {
        /* v1.21：网络验收——glibc 程序里 socket/connect/send/recv。
           程序以为在跟 Linux 内核要网络，翻译官把 socket 四件套
           翻成 MiniOS 自己的 TCP 栈（e1000 网卡 + QEMU user-net）。 */
        u64 entry = elf_load_disk(LINUX_PROGNET_LBA);
        if (!entry) { printf("linux7: bad or unsupported ELF\n"); return; }
        printf("loading glibc network demo (socket/connect/send/recv)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linux8")) {
        /* v1.22：管道验收——glibc 程序里 pipe/fork/dup2/exec，
           子进程把 stdout 接到管道上再 exec /bin/hello，
           父进程读管道收全部输出。顺带验 nanosleep。 */
        u64 entry = elf_load_disk(LINUX_PROGPIPE_LBA);
        if (!entry) { printf("linux8: bad or unsupported ELF\n"); return; }
        printf("loading glibc pipe demo (pipe/fork/dup2/exec + nanosleep)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "busybox") || str_eq(line, "linux9")) {
        /* v1.25：Alpine busybox（静态 musl）当多合一工具箱。
           busybox <applet> [args...]：把整行拆成真实 argv 布进
           用户栈，busybox 按 argv[1] 挑工具（如 ls）。
           裸敲 busybox/linux9 = 演示：ls / */
        static const char *bb_demo[3] = { "busybox", "ls", "/" };
        const char **args = bb_demo;
        int nargs = 3;
        const char *p = arg;
        if (p && p[0]) {
            /* 逐词拆：split_arg 原地写 0，字符串留在 shell 行缓冲里，
               linux_exec 布栈时拷走，程序跑起来后就不依赖了。
               argv[0] 固定 "busybox"，用户词从 argv[1] 起。 */
            linux_argv[0] = "busybox";
            nargs = 1;
            for (int i = 1; i < 8 && p; i++) {
                linux_argv[i] = p;
                nargs = i + 1;
                p = split_arg((char *)p);
                while (p && *p == ' ') p++;      /* 连续空格容错 */
            }
            args = linux_argv;
        }
        u64 entry = elf_load_disk(BUSYBOX_LBA);
        if (!entry) { printf("busybox: bad or unsupported ELF\n"); linux_argc = 0; return; }
        printf("loading busybox (argv[%d]):", nargs);
        for (int i = 0; i < nargs; i++) printf(" %s", args[i]);
        printf("\n");
        linux_argc = nargs;                      /* 布栈开关：>0 = 用真实 argv */
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        linux_argc = 0;                          /* 用完清零，别污染下一个程序 */
        return;
    } else if (str_eq(line, "linux10")) {
        /* v1.25：文件操作验收——mkdir/open/rename/stat/unlink/rmdir/
           opendir+readdir，glibc 全套目录 API 在 MiniOS 上跑通 */
        u64 entry = elf_load_disk(GLIBC_FS_LBA);
        if (!entry) { printf("linux10: bad or unsupported ELF\n"); return; }
        printf("loading glibc file-ops demo (mkdir/rename/stat/unlink/readdir)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "save")) {
        if (!user_is_root()) { printf("%s", L("save: permission denied (su first)\n",
                                               "没有权限：写盘要 root（先 su）\n")); return; }
        if (!arg || !arg[0]) { printf("usage: save <name>\n"); return; }
        save_cmd(arg);
    } else if (str_eq(line, "load")) {
        if (!arg || !arg[0]) { printf("usage: load <name>\n"); return; }
        load_cmd(arg);
    } else if (str_eq(line, "spawn")) {
        int id = sched_spawn(task_counter);
        if (id >= 0) printf("spawned task %d (counter)\n", id);
        else if (id == -1) printf("spawn: no free task slot\n");
        else printf("spawn: out of memory\n");
    } else if (str_eq(line, "kill")) {
        /* v1.0：收掉一个用户任务 */
        if (!arg || !arg[0]) { printf("usage: kill <task#>\n"); return; }
        int r = sched_kill(atoi_simple(arg));
        if (r == 0) printf("killed task %d\n", atoi_simple(arg));
        else if (r == -1) printf("kill: no such task\n");
        else if (r == -2) printf("kill: can't kill system tasks\n");
        else printf("kill: can't kill myself\n");
    } else if (str_eq(line, "prio")) {
        /* v1.0：调优先级，数字 = 每轮连续占有的 tick 数 */
        if (!arg || !arg[0]) { printf("usage: prio <task#> <1-5>\n"); return; }
        int n = atoi_simple(arg);
        char *p = split_arg(arg);
        if (!p || !p[0]) { printf("usage: prio <task#> <1-5>\n"); return; }
        if (sched_setprio(n, atoi_simple(p)) == 0)
            printf("task %d priority -> %d\n", n, atoi_simple(p));
        else
            printf("prio: no such task\n");
    } else if (str_eq(line, "wpoke")) {
        /* v1.0：故意往内核只读代码区写一笔，看页保护拦不拦 */
        if (!user_is_root()) { printf("%s", L("wpoke: permission denied (su first)\n",
                                               "没有权限：捅内核内存要 root（先 su）\n")); return; }
        printf("wpoke: writing to kernel text at 0x8300...\n");
        *(volatile u32 *)0x8300 = 0x41414141;    /* 应触发 #PF 被拦下 */
        printf("wpoke: you won't see this line (skipped by #PF)\n");
    } else if (str_eq(line, "script")) {
        if (!arg || !arg[0]) { printf("usage: script <name>\n"); return; }
        const char *body = fs_read(arg);
        if (!body) { printf("script: no such file\n"); return; }
        if (script_depth >= 3) { printf("script: too deep (max 3)\n"); return; }
        script_depth++;
        char seg[128];
        int i = 0;
        while (body[i]) {
            int j = 0;
            while (body[i] && body[i] != ';' && j < 127) seg[j++] = body[i++];
            seg[j] = 0;
            if (body[i] == ';') i++;
            exec_line(seg);       /* v1.1：脚本里也能用管道 */
        }
        script_depth--;
    } else if (str_eq(line, "art")) {
        art_run();
    } else if (str_eq(line, "art1")) {
        art_once();
    } else if (str_eq(line, "corrupt")) {
        /* v0.9 演示：故意踩内存越界，看分配器报警 */
        u8 *p = kmalloc(8);
        if (!p) { printf("corrupt: out of memory\n"); return; }
        printf("corrupt: block at %x, writing past the end...\n", (u64)p);
        p[8] = 0xFF; p[9] = 0xFF; p[10] = 0xFF; p[11] = 0xFF;   /* 踩尾哨兵 */
        kfree(p);                                                /* 应触发报警 */
        printf("corrupt: done (sentinel repaired, heap intact)\n");
    } else if (str_eq(line, "ls2")) {
        /* v1.1：第二块盘的目录 */
        disk2_ls();
    } else if (str_eq(line, "put2")) {
        if (!user_is_root()) { printf("%s", L("put2: permission denied (su first)\n",
                                               "没有权限：写第二块盘要 root（先 su）\n")); return; }
        if (!arg || !arg[0]) { printf("usage: put2 <file>\n"); return; }
        int r = disk2_put(arg);
        if (r == 0) printf("put2: %s copied to 2nd disk\n", arg);
        else if (r == -1) printf("put2: no such file in memory\n");
        else if (r == -2) printf("put2: file too big (64KB max)\n");
        else if (r == -4) printf("put2: 2nd disk directory full\n");
        else printf("put2: disk error\n");
    } else if (str_eq(line, "get2")) {
        if (!arg || !arg[0]) { printf("usage: get2 <file>\n"); return; }
        int r = disk2_get(arg);
        if (r == 0) printf("get2: %s loaded from 2nd disk\n", arg);
        else if (r == -1) printf("get2: not found on 2nd disk\n");
        else if (r == -2) printf("get2: memory fs full\n");
        else printf("get2: disk error\n");
    } else if (str_eq(line, "mfs")) {
        /* v1.15：磁盘文件系统状态 */
        mfs_info();
    } else if (str_eq(line, "mmkdir")) {
        if (!user_is_root()) { printf("%s", L("mmkdir: permission denied (su first)\n",
                                               "没有权限：建目录要 root（先 su）\n")); return; }
        if (!arg || !arg[0]) { printf("usage: mmkdir /a/b\n"); return; }
        int r = mfs_mkdir(arg);
        if (r == 0) printf("mkdir: %s created\n", arg);
        else if (r == -2) printf("mkdir: already exists\n");
        else if (r == -3) printf("mkdir: inode table full\n");
        else printf("mkdir: bad path or disk error\n");
    } else if (str_eq(line, "mls")) {
        if (mfs_ls(arg && arg[0] ? arg : "/"))
            printf("mls: no such directory\n");
    } else if (str_eq(line, "mcat")) {
        if (!arg || !arg[0]) { printf("usage: mcat /path/file\n"); return; }
        static char fbuf[16384];
        int n = mfs_read_file(arg, fbuf, sizeof(fbuf) - 1);
        if (n < 0) { printf("mcat: no such file\n"); return; }
        fbuf[n] = 0;
        printf("%s", fbuf);
        if (n && fbuf[n - 1] != '\n') console_putc('\n');
    } else if (str_eq(line, "mwrite")) {
        if (!user_is_root()) { printf("%s", L("mwrite: permission denied (su first)\n",
                                               "没有权限：写盘要 root（先 su）\n")); return; }
        if (!arg || !arg[0]) { printf("usage: mwrite /path/file <text>\n"); return; }
        char *text = split_arg(arg);
        if (!text || !text[0]) { printf("usage: mwrite /path/file <text>\n"); return; }
        int len = str_len8(text);
        int r = mfs_write_file(arg, text, (u32)len);
        if (r == 0) printf("mwrite: %s saved (%d B, on disk)\n", arg, len);
        else if (r == -2) printf("mwrite: file too big (69.5KB max)\n");
        else if (r == -3) printf("mwrite: that's a directory\n");
        else if (r == -4) printf("mwrite: inode table full\n");
        else printf("mwrite: bad path or disk error\n");
    } else if (str_eq(line, "mrm")) {
        if (!user_is_root()) { printf("%s", L("mrm: permission denied (su first)\n",
                                               "没有权限：删除要 root（先 su）\n")); return; }
        if (!arg || !arg[0]) { printf("usage: mrm /path\n"); return; }
        int r = mfs_rm(arg);
        if (r == 0) printf("mrm: %s deleted\n", arg);
        else if (r == -2) printf("mrm: can't remove root\n");
        else if (r == -3) printf("mrm: directory not empty\n");
        else printf("mrm: no such file\n");
    } else if (str_eq(line, "echo")) {
        if (arg) printf("%s\n", arg);
        else if (pipe_in) printf("%s\n", pipe_in);   /* v1.1：echo 接管道 */
        else console_putc('\n');
    } else if (str_eq(line, "count")) {
        /* v1.1：数一数管道里来了多少字节、多少行 */
        if (!pipe_in) { printf("count: needs pipe input (cmd | count)\n"); return; }
        int chars = 0, lines = 0;
        while (pipe_in[chars]) {
            if (pipe_in[chars] == '\n') lines++;
            chars++;
        }
        if (chars && pipe_in[chars - 1] != '\n') lines++;
        printf("%d chars, %d lines\n", chars, lines);
    } else if (str_eq(line, "grep")) {
        /* v1.1：只留管道里含关键词的行 */
        if (!pipe_in) { printf("grep: needs pipe input (cmd | grep <word>)\n"); return; }
        if (!arg || !arg[0]) { printf("usage: cmd | grep <word>\n"); return; }
        int alen = 0;
        while (arg[alen]) alen++;
        const char *p = pipe_in;
        while (*p) {
            const char *e = p;
            while (*e && *e != '\n') e++;
            int len = (int)(e - p);
            int found = 0;
            for (int i = 0; i + alen <= len; i++) {
                int k = 0;
                while (k < alen && p[i + k] == arg[k]) k++;
                if (k == alen) { found = 1; break; }
            }
            if (found) {
                char lb[128];
                int m = len < 127 ? len : 127;
                for (int i = 0; i < m; i++) lb[i] = p[i];
                lb[m] = 0;
                printf("%s\n", lb);
            }
            p = (*e == '\n') ? e + 1 : e;
        }
    } else if (str_eq(line, "net")) {
        /* v1.2：报网卡家底 */
        net_info();
    } else if (str_eq(line, "dhcp")) {
        /* v1.2：向虚拟 NAT 报到，领一个 IP */
        printf("dhcp: asking for an address...\n");
        int r = net_dhcp();
        if (r == 0) printf("dhcp: done! run 'net' to see it\n");
        else printf("dhcp: failed (%d)\n", r);
    } else if (str_eq(line, "ping")) {
        /* v1.2：喊一嗓子看对方应不应 */
        if (!arg || !arg[0]) { printf("usage: ping <ip>\n"); return; }
        int r = net_ping(arg);
        if (r == -1) printf("ping: no network card\n");
        else if (r == -2) printf("ping: no IP yet, run 'dhcp' first\n");
        else if (r == -3) printf("ping: bad IP (each part max 255)\n");
        else if (r == -4) printf("ping: who is %s? (ARP no answer)\n", arg);
        else if (r != 0) printf("ping: no reply from %s\n", arg);
    } else if (str_eq(line, "ping6")) {
        /* v1.2+：IPv6 一条龙——喊路由器、SLAAC 领地址、ping 路由器 */
        int r = net_ping6();
        if (r == -1) printf("ping6: no network card\n");
        else if (r == -2) printf("ping6: no router answered (RA timeout)\n");
        else if (r == -3) printf("ping6: RA had no prefix, SLAAC failed\n");
        else if (r != 0) printf("ping6: no reply from router\n");
    } else if (str_eq(line, "dns")) {
        /* v1.3：拿域名换 IP，问虚拟 NAT 的 DNS 柜台 */
        if (!arg || !arg[0]) { printf("usage: dns <name>\n"); return; }
        int r = net_dns(arg);
        if (r == -1) printf("dns: no network card\n");
        else if (r == -2) printf("dns: no IP yet, run 'dhcp' first\n");
        else if (r == -3) printf("dns: bad name\n");
        else if (r == -4) printf("dns: no answer (timeout)\n");
        else if (r == -7) printf("dns: %s does not exist\n", arg);
        else if (r == -6) printf("dns: no address record for %s\n", arg);
        else if (r != 0) printf("dns: server said no (code %d)\n", -5 - r);
    } else if (str_eq(line, "ip")) {
        /* v1.5：给内网卡配静态地址，MiniOS 升级成路由器 */
        if (!arg || !arg[0]) { printf("usage: ip <a.b.c.d>\n"); return; }
        int r = net_set_ip(arg);
        if (r == -1) printf("ip: need a second NIC (only %d found)\n", 1);
        else if (r == -3) printf("ip: bad IP (each part max 255)\n");
    } else if (str_eq(line, "nat")) {
        /* v1.5：看 NAT 翻译登记表 */
        net_nat_info();
    } else if (str_eq(line, "say")) {
        /* v1.6：两机聊天，UDP 7777 */
        if (!arg || !arg[0]) { printf("usage: say <message>\n"); return; }
        int r = net_chat_send(arg);
        if (r == -1) printf("say: no network card\n");
        else if (r == -2) printf("say: no one has said hi yet (peer unknown)\n");
        else if (r == -3) printf("say: no IP yet, run 'ip <a.b.c.d>' first\n");
        else if (r == -4) printf("say: router not found (ARP no answer)\n");
    } else if (str_eq(line, "name")) {
        /* v1.11：给聊天起名，say 的消息前面带它 */
        if (!arg || !arg[0]) { printf("usage: name <your-name>\n"); return; }
        net_chat_name(arg);
        printf("chat name: %s\n", arg);
    } else if (str_eq(line, "web")) {
        /* v1.10：文本浏览器——DNS 换 IP，TCP 连 80，GET 拿网页，
         * 挖掉标签打印正文（图没有，字都在） */
        if (!arg || !arg[0]) { printf("usage: web <url>\n"); return; }
        net_web(arg);
    } else if (str_eq(line, "wget")) {
        /* v1.24：下载管理器——HTTP GET 拿文件，存进 MFS */
        if (!arg || !arg[0]) { printf("usage: wget <url> <file>\n"); return; }
        char *file = split_arg(arg);
        if (!file || !file[0]) { printf("usage: wget <url> <file>\n"); return; }
        net_wget(arg, file);
    } else if (str_eq(line, "install")) {
        /* v1.24：安装软件器——把 ELF 登记成可运行命令 */
        if (!arg || !arg[0]) { install_cmd(0, 0); return; }
        char *name = split_arg(arg);
        install_cmd(arg, name);
    } else if (str_eq(line, "desktop")) {
        /* v1.7：antiX 风格图形桌面（鼠标 + 图标 + 时钟工具条） */
        desktop_run();
    } else if (str_eq(line, "e1000")) {
        /* v1.5 调试：双卡收发环现场 */
        e1000_debug();
    } else if (str_eq(line, "lang")) {
        /* v1.8：切换界面语言（顺带切中文行高，清屏重画） */
        if (arg && str_eq(arg, "cn")) {
            g_lang = 1;
            console_cn(1);
            console_clear();
            printf("%s", "已切换到中文（help 看命令；lang en 换回英文）\n");
        } else if (arg && str_eq(arg, "en")) {
            g_lang = 0;
            console_cn(0);
            console_clear();
            printf("switched to English (lang cn for Chinese)\n");
        } else {
            printf("usage: lang <cn|en>\n");
        }
    } else if (str_eq(line, "py")) {
        /* v1.9：拼音输入法开关。开着时字母进拼音缓冲，空格出候选，
         * 数字选字，选中的汉字以 UTF-8 插进命令行，write/say 都能用 */
        py_on = !py_on;
        py_len = 0; py_cand = 0; py_hits = 0; py_w = 3;   /* 切换时清掉半截拼音 */
        if (py_on)
            printf("%s", L("pinyin ON: type letters, SPACE shows candidates, digit picks one; 'py' turns it off\n",
                           "拼音输入开：打字母，空格出候选，数字选字；再输 py 关掉\n"));
        else
            printf("%s", L("pinyin OFF\n", "拼音输入关\n"));
    } else if (str_eq(line, "whoami")) {
        if (is_root) printf("%s", L("root (administrator)\n", "root（管理员）\n"));
        else printf("%s", L("user (plain user; su to become root)\n",
                            "user（普通用户；输 su 变 root）\n"));
    } else if (str_eq(line, "su")) {
        /* v1.8：输 root 密码升级；已经是 root 就不用了 */
        if (is_root) { printf("%s", L("su: you are already root\n", "你已经是 root 了\n")); return; }
        printf("%s", L("password: ", "密码："));
        char pw[32];
        read_password(pw, 32);
        if (pw_check(pw)) {
            is_root = 1;
            printf("%s", L("now you are root (exit to drop back)\n",
                           "对了，现在是 root 了（exit 退回普通用户）\n"));
        } else {
            printf("%s", L("su: wrong password\n", "密码错了\n"));
        }
    } else if (str_eq(line, "exit")) {
        if (is_root) {
            is_root = 0;
            printf("%s", L("dropped back to plain user\n", "退回普通用户了\n"));
        } else {
            printf("%s", L("exit: you are not root\n", "你本来就不是 root\n"));
        }
    } else if (str_eq(line, "passwd")) {
        /* v1.8：root 改密码，只存 SHA-256 摘要，重启恢复默认 minios */
        if (!is_root) { printf("%s", L("passwd: permission denied (su first)\n",
                                        "没有权限：改密码要 root（先 su）\n")); return; }
        printf("%s", L("new password: ", "输新密码："));
        char pw[32];
        read_password(pw, 32);
        if (!pw[0]) { printf("%s", L("passwd: empty password, kept old\n", "空密码不算，还是旧的\n")); return; }
        pwrec.iter = PW_ITER;
        pw_make_salt(pwrec.salt);
        pw_hash(pw, pwrec.salt, pwrec.iter, pwrec.hash);
        pw_save();
        printf("%s", L("password updated (salted, 5000 rounds, saved to disk)\n",
                        "密码改好了（加盐 5000 轮，已存盘，重启也有效）\n"));
    } else if (str_eq(line, "pwinfo")) {
        /* v1.24：看一眼密码记录长什么样（root）——盐每次改密码都换，
         * 同一个密码两次改完的摘要完全不同，这就是加盐的意义 */
        if (!is_root) { printf("%s", L("pwinfo: permission denied (su first)\n",
                                        "没有权限：看密码记录要 root（先 su）\n")); return; }
        printf("salt  : ");
        for (int i = 0; i < 16; i++) printf("%x%x", pwrec.salt[i] >> 4, pwrec.salt[i] & 15);
        printf("\nhash  : ");
        for (int i = 0; i < 32; i++) printf("%x%x", pwrec.hash[i] >> 4, pwrec.hash[i] & 15);
        printf("\nrounds: %d (disk2 LBA %d)\n", pwrec.iter, PW_LBA);
        /* 顺手量一次完整迭代的耗时：rdtsc 周期数，按 ~2.4GHz 折算毫秒 */
        {
            u8 d[32];
            u64 t0 = rdtsc();
            pw_hash("timing-probe", pwrec.salt, pwrec.iter, d);
            u64 t1 = rdtsc();
            u64 cyc = t1 - t0;
            printf("speed : one %d-round hash = %d.%dM cycles (~%d ms)\n",
                   pwrec.iter,
                   (int)(cyc / 1000000U), (int)((cyc / 100000U) % 10U),
                   (int)(cyc / 2400U / 1000U));
        }
    } else {
        /* v1.24：不是内置命令，先查安装清单——install 登记过的
           程序敲名字直接跑（走兼容层，跟 linux2 一个待遇） */
        u32 ilba = inst_lookup(line);
        if (ilba) {
            u64 entry = elf_load_disk_sl(ilba, 1);
            if (!entry) { printf("%s: bad ELF (LBA %d)\n", line, (int)ilba); return; }
            printf("loading installed program '%s' (compat layer)...\n", line);
            linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
            return;
        }
        printf("%s", L("unknown: ", "没这个命令："));
        printf("%s  ", line);
        printf("%s", L("(try help)\n", "（试试 help）\n"));
    }
}

/* v1.1：一行可能带管道。左边命令的输出接住，喂给右边 */
static void exec_line(char *line) {
    char *bar = 0;
    for (char *p = line; *p; p++)
        if (*p == '|') { bar = p; break; }
    if (!bar) { run_cmd(line); return; }
    *bar = 0;
    char *right = bar + 1;
    while (*right == ' ') right++;
    console_capture(pipe_buf, 512);      /* 左边输出别上屏，接住 */
    run_cmd(line);
    console_capture(0, 0);
    int n = console_captured_len();
    while (n > 0 && pipe_buf[n - 1] == '\n') pipe_buf[--n] = 0;  /* 去尾换行 */
    pipe_in = pipe_buf;
    run_cmd(right);
    pipe_in = 0;
}

/* ---- v1.1 Tab 补全：按已知命令表补第一个词 ---- */
static const char *cmd_tab[] = {
    "help", "clear", "echo", "uptime", "ticks", "tasks", "mem",
    "alloc", "free", "send", "recv", "ls", "write", "read", "del",
    "run", "save", "load", "spawn", "kill", "prio", "wpoke",
    "script", "art", "art1", "corrupt",
    "count", "grep", "ls2", "put2", "get2", "run3", "linux", "linux2",
    "linux3", "linux4", "linux5", "linux6", "linux7", "linux8",
    "busybox", "linux9", "linux10",
    "net", "dhcp", "ping", "ping6", "dns", "ip", "nat", "say", "name", "web", "desktop", "e1000",
    "wget", "install",
    "lang", "py", "whoami", "su", "exit", "passwd", "pwinfo", 0
};

static void tab_complete(void) {
    if (shell_len == 0) return;
    for (int i = 0; i < shell_len; i++)
        if (shell_line[i] == ' ') return;    /* 只补第一个词 */
    int nmatch = 0;
    const char *hit = 0;
    for (int i = 0; cmd_tab[i]; i++) {
        const char *c = cmd_tab[i];
        int j = 0;
        while (j < shell_len && c[j] == shell_line[j]) j++;
        if (j == shell_len) { nmatch++; hit = c; }
    }
    if (nmatch == 0) return;
    if (nmatch == 1) {                       /* 唯一匹配：补完剩下的字符 */
        int k = shell_len;
        while (hit[k]) { shell_line[k] = hit[k]; console_putc(hit[k]); k++; }
        shell_line[k] = 0;
        shell_len = k;
        return;
    }
    /* 多个候选：列出来，再把输入行原样请回台上 */
    console_putc('\n');
    for (int i = 0; cmd_tab[i]; i++) {
        const char *c = cmd_tab[i];
        int j = 0;
        while (j < shell_len && c[j] == shell_line[j]) j++;
        if (j == shell_len) printf("  %s", c);
    }
    console_putc('\n');
    print_prompt();
    for (int i = 0; i < shell_len; i++) console_putc(shell_line[i]);
}

/* ---- 历史命令（↑/↓ 翻） ---- */
#define HIST_MAX 4
static char hist[HIST_MAX][128];
static int hist_count = 0;     /* 存了几条 */
static int hist_pos = 0;       /* 0 = 正在输入；n = 往回翻 n 条 */

static void hist_push(const char *l) {
    if (!l[0]) return;
    if (hist_count && str_eq(hist[hist_count - 1], l)) {
        hist_pos = 0;
        return;
    }
    if (hist_count < HIST_MAX) {
        int i;
        for (i = 0; l[i]; i++) hist[hist_count][i] = l[i];
        hist[hist_count][i] = 0;
        hist_count++;
    } else {
        for (int j = 0; j < HIST_MAX - 1; j++)
            for (int i = 0; i < 128; i++) hist[j][i] = hist[j + 1][i];
        int i;
        for (i = 0; l[i]; i++) hist[HIST_MAX - 1][i] = l[i];
        hist[HIST_MAX - 1][i] = 0;
    }
    hist_pos = 0;
}

/* 用历史记录替换当前半行：先擦旧的，再画新的 */
static void line_replace(int old_len, const char *new) {
    for (int i = 0; i < old_len; i++) console_putc('\b');
    int n = 0;
    while (new[n]) { console_putc(new[n]); n++; }
    for (int i = 0; i < n; i++) shell_line[i] = new[i];
    shell_line[n] = 0;
    shell_len = n;
}

void task_shell(void) {
    int len = 0;
    pw_load();               /* v1.24：开机读密码记录，盘上没有就造默认的 */
    at_prompt = 1;
    print_prompt();
    for (;;) {
        int c = kbd_getchar();
        if (c < 0) {
            asm volatile("hlt");   /* 没按键就睡，中断来了再醒 */
            continue;
        }
        if (py_on && c >= 'A' && c <= 'Z') c += 32;   /* 拼音只要小写 */
        if (py_on && c >= 'a' && c <= 'z') {
            /* 字母：进拼音缓冲（第一个字母也开始拼） */
            if (py_len < 9) {
                py_buf[py_len++] = (char)c;
                py_buf[py_len] = 0;
                py_cand = 0;
                console_putc((char)c);
            }
            continue;
        }
        if (py_on && py_len > 0) {
            /* 正在拼：退格删字母，空格出候选，数字选字 */
            if (c == '\b') {
                py_len--; py_buf[py_len] = 0; py_cand = 0;
                console_putc('\b'); console_putc(' '); console_putc('\b');
                continue;
            }
            if (c == ' ') {
                /* v1.11：先试词组（整串拼音对一个词），再退回单字 */
                const char *ph = ime_phrase_lookup(py_buf);
                if (ph) {
                    py_hits = ph; py_w = 6; py_cand = 1;
                    py_show_cands(len);
                } else {
                    py_hits = ime_lookup(py_buf); py_w = 3;
                    if (py_hits) { py_cand = 1; py_show_cands(len); }
                    else {           /* 没这个音节：字母原样进命令行再补空格 */
                        len = py_flush(len);
                        if (len < 127) {
                            shell_line[len++] = ' '; shell_line[len] = 0;
                            shell_len = len;
                            console_putc(' ');
                        }
                    }
                }
                continue;
            }
            if (c >= '1' && c <= '8' && py_cand) {
                len = py_pick(c - '0', len);
                continue;
            }
            len = py_flush(len);   /* 其他键：字母先交上去，按普通键办 */
        }
        if (c == 1) {              /* ↑：翻上一条 */
            if (hist_pos < hist_count) {
                hist_pos++;
                line_replace(len, hist[hist_count - hist_pos]);
                len = shell_len;
            }
        } else if (c == 2) {       /* ↓：翻回来 */
            if (hist_pos > 0) {
                hist_pos--;
                line_replace(len, hist_pos ? hist[hist_count - hist_pos] : "");
                len = shell_len;
            }
        } else if (c == '\n') {
            shell_line[shell_len] = 0;   /* 用 shell_len：Tab 补全只改它不改编号 */
            shell_len = 0;         /* 整行下台，心跳可以随便打印了 */
            at_prompt = 0;
            console_putc('\n');
            hist_push(shell_line);
            sched_hold(1);         /* 命令输出整段不打断 */
            exec_line(shell_line);
            sched_hold(0);
            len = 0;
            print_prompt();
            at_prompt = 1;
        } else if (c == '\b') {
            if (len) {
                len--;
                shell_len = len;
                console_putc('\b');
                console_putc(' ');
                console_putc('\b');
            }
        } else if (c == '\t') {
            tab_complete();        /* v1.1：Tab 补全 */
        } else if (len < 127) {
            shell_line[len++] = (char)c;
            shell_len = len;
            console_putc((char)c);
        }
    }
}

void task_heartbeat(void) {
    u32 last = 0;
    char m[MSG_LEN];
    for (;;) {
        net_poll();                 /* 每个 tick 泵一遍收包：路由机要一直听 */
        if (sys_ticks - last >= 500) {          /* 5 秒一报 */
            last = sys_ticks;
            /* 画字慢了 60 倍，一条要打好几个 tick；
               打印期间禁止切换，别让 shell 的回显插进句子中间 */
            sched_hold(1);
            hb_print_begin();
            printf("[b] heartbeat, uptime %d s\n", sys_ticks / 100);
            hb_print_end();
            /* 念收到的信，并每封回一个 ack */
            while (mbox_recv(BOX_HB, m) == 0) {
                hb_print_begin();
                printf("[b] got: %s\n", m);
                hb_print_end();
                mbox_send(BOX_SH, "ack");
            }
            sched_hold(0);
        } else {
            asm volatile("hlt");   /* 没到点就睡，等下一个计时器中断 */
        }
    }
}
