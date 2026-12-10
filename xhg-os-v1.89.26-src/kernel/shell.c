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
char shell_line[256];
int  shell_len = 0;
static int at_prompt = 0;    /* 提示符正挂在屏幕上，但还没打字 */

/* ---- v1.8：语言 + 用户 ----
 * g_lang: 0=英文 1=中文；L() 按当前语言挑消息。
 * 用户：开机默认普通用户，su 输对密码变 root。
 * v1.24 起 root 密码改存「盐 + 迭代摘要」并落盘（见下方 pw_ 一族），
 * 不再是裸 SHA-256，改密码重启也不丢。
 * v1.52 多用户：cur_uid = -1 普通用户（开机默认）/ 0 root /
 * 1000 系统服务管理员（投屏这类核心服务用，密码 XHG）/
 * 2000 调试（免密）。uid 1000 的摘要开机按当前盐派生——
 * 不落盘、不写死在镜像里，root 改密码它也不跟着变。 */
static int g_lang = 0;
static int cur_uid = -1;
static u8 uid1000_hash[32];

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

/* v1.62：给 smp.c 等模块读当前语言（0=英文 1=中文） */
int shell_lang(void) {
    return g_lang;
}

static void print_prompt(void) {
    console_set_color(0x0E);
    console_puts(L("xhg> ", "XHG> "));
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
    for (int i = 0; i < py_len && len < 255; i++) shell_line[len++] = py_buf[i];
    shell_line[len] = 0;
    shell_len = len;
    py_len = 0; py_cand = 0; py_hits = 0;
    return len;
}

static int user_is_root(void) { return cur_uid == 0; }

/* v1.52：服务身份核对——以后投屏这类核心服务起来时先报 uid 1000；
 * 调试程序报 uid 2000。普通用户（-1）谁都不算。 */
static int user_is_uid(int uid) { return cur_uid == uid; }

/* v1.65：写盘类内置操作的身份闸——root 或 uid 1000 都放行。
 * uid 1000 开机自动就有（核心服务身份），所以开机即可写盘，
 * 不用再 su；uid -1（谁都不算）仍然挡住。 */
static int disk_write_ok(void) {
    return user_is_root() || user_is_uid(1000);
}

/* v1.54：兼容层接入 uid 1000——linux 系列与 busybox 是核心服务身份
 * 专属，root 也不放行（与 cast 同一规矩：核心服务挂最小权限身份跑） */
static int compat_uid_ok(void) {
    if (user_is_uid(1000)) return 1;
    printf("%s", L("compat: permission denied (need uid 1000, su 1000 first)\n",
                   "compat: 需要系统服务身份（先 su 1000）\n"));
    return 0;
}

/* v1.54：给兼容层报真实身份（linuxabi 的 auxv / getuid 用）。
 * 普通用户 -1 正常到不了兼容层（有门禁），兜底报 1000 维持老行为 */
int user_current_uid(void) { return cur_uid >= 0 ? cur_uid : 1000; }

/* ---- v1.65：PC 喇叭公共发声（beep 命令 / 开机曲 / 报错音共用） ----
 * PIT 通道 2 出方波，喇叭门开够时长自动闭嘴。freq 20–20000Hz，
 * ms 1–2000，超界收进来。调用方须在中断已开的任务环境（等时钟用 hlt）。 */
void speaker_play(u32 freq, u32 ms) {
    if (freq < 20) freq = 20;
    if (freq > 20000) freq = 20000;
    if (ms < 1) ms = 1;
    if (ms > 2000) ms = 2000;
    u32 div = 1193182 / freq;
    outb(0x43, 0xB6);
    outb(0x42, div & 0xFF);
    outb(0x42, (div >> 8) & 0xFF);
    u8 st = inb(0x61);
    outb(0x61, st | 3);
    u32 end = sys_ticks + ms / 10 + 1;
    while ((i32)(sys_ticks - end) < 0) asm volatile("hlt");
    outb(0x61, st & ~3);
}

/* 音符之间的静默（毫秒），开机曲分音符用 */
static void speaker_rest(u32 ms) {
    u32 end = sys_ticks + ms / 10 + 1;
    while ((i32)(sys_ticks - end) < 0) asm volatile("hlt");
}

/* v1.65：开机自作曲（用户点单「开机来一段自作曲」）——
 * 四音上行琶音 C5-E5-G5-C6，轻快不拖时间（约 0.7 秒） */
static void boot_melody(void) {
    speaker_play(523, 110);  speaker_rest(30);
    speaker_play(659, 110);  speaker_rest(30);
    speaker_play(784, 110);  speaker_rest(30);
    speaker_play(1047, 220);
}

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
extern u64 elf_load_disk_sl(u32 lba, int slave);     /* elf.c：指定主从盘 */
/* 内核无 string.h：自带的子串查找（strstr 等价物） */
static const char *has_sub(const char *hay, const char *needle) {
    if (!*needle) return hay;
    for (; *hay; hay++) {
        const char *a = hay, *b = needle;
        while (*a && *b && *a == *b) { a++; b++; }
        if (!*b) return hay;
    }
    return 0;
}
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


/* v1.66：后台打印静音闸——edit 编辑器整个会话占着画面，
 * 心跳/计数器这类插屏会把编辑画面打花。编辑器进来置 1，
 * 退出置 0；静音期间 hb_print_begin 报 0，调用方整个跳过打印
 * （网络照常泵，只是不出声）。v1.66 教训：光让 begin/end 闭嘴
 * 没用，夹在中间的 printf 该打还是打——必须让调用方整段跳过。 */
static int hb_quiet;

/* 别的任务要打印了：台上有人或光标在行中间，就先另起一行。
 * 返回 1=可以打（打完调 hb_print_end），0=静音期别打。 */
int hb_print_begin(void) {
    if (hb_quiet) return 0;
    if (shell_len > 0 || at_prompt || console_midrow()) console_putc('\n');
    return 1;
}

/* 打印完了：把提示符和半行原样请回台上 */
void hb_print_end(void) {
    if (hb_quiet) return;
    if (shell_len > 0) {
        print_prompt();
        for (int i = 0; i < shell_len; i++)
            console_putc(shell_line[i]);
    } else if (at_prompt) {
        print_prompt();
    }
}

/* v1.77：fb 图形程序（links 等）open /dev/fb0 时自动静音、
 * 全部关掉时解除——和 edit 的手动置位共用同一把闸。 */
void hb_set_quiet(int on) {
    hb_quiet = on;
}

static int str_eq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

/* v1.38：前缀比较——b 是 a 的开头就算命中（dns server/backup 子命令用） */
static int str_head(const char *a, const char *b) {
    while (*b) {
        if (*a != *b) return 0;
        a++; b++;
    }
    return 1;
}

/* v1.43：往缓冲里追加字符串（https 命令拼 HTTP 请求用，超cap截断） */
static void sappend(char *d, int *n, int cap, const char *s) {
    while (*s && *n < cap - 1) d[(*n)++] = *s++;
    d[*n] = 0;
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
    if (hb_print_begin()) {
        printf("[app] %s\n", s);
        hb_print_end();
    }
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
/* v1.42：64KB 文件搬运缓冲与 disk2.c 共享一份（fs_io_buf），
 * 两处不会并发（都只在 shell 命令里同步用），省下 64KB 内核 BSS。 */
extern u8 *fs_io_buf;
#define filebuf fs_io_buf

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
            if (hb_print_begin()) {
                printf("[c] counter: %d\n", ++n);
                hb_print_end();
            }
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

/* ---- v1.65 命令别名：alias 名字=命令串，敲名字等于敲整串 ----
 * 只展开第一层（别名值里再写别名不套娃），表满 8 个为止。 */
#define ALIAS_MAX  8
#define ALIAS_NAME 16
#define ALIAS_VAL  96
static char alias_name[ALIAS_MAX][ALIAS_NAME];
static char alias_val[ALIAS_MAX][ALIAS_VAL];
static int  alias_count = 0;

static int alias_lookup(const char *name, const char **out) {
    for (int i = 0; i < alias_count; i++)
        if (str_eq(alias_name[i], name)) { *out = alias_val[i]; return 1; }
    return 0;
}

/* v1.59：跑一次 ai 程序（raw 模式），问题任意长度——拆词喂 argv。
 * ai/cloud 命令与 aiagent 共用。 */
static void run_ai_app(const char *q) {
    static char qbuf[512];
    int n = 0;
    while (q[n] && n < (int)sizeof(qbuf) - 1) { qbuf[n] = q[n]; n++; }
    qbuf[n] = 0;
    char *argvs[16];
    int argc_ = 0;
    argvs[argc_++] = (char *)"-r";
    char *p = qbuf;
    while (*p && argc_ < 16) {
        while (*p == ' ') p++;
        if (!*p) break;
        argvs[argc_++] = p;
        while (*p && *p != ' ') p++;
        if (*p) { *p = 0; p++; }
    }
    for (int k = 0; k < argc_; k++) linux_argv[k] = argvs[k];
    linux_argc = argc_;
    u64 entry = elf_load_disk(LINUX_PROGAI_LBA);
    if (!entry) { printf("ai: bad or unsupported ELF\n"); linux_argc = 0; return; }
    linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
    linux_argc = 0;
}

/* v1.59：AI 自己敲终端——目标进来自主循环：问 GLM 要一条命令，
 * 执行、看输出、接着要，直到它说 DONE 或步数用完。 */
static void ai_agent_run(const char *goal);

/* ============================================================
 * v1.66 — edit：文本编辑器（行编辑，ed 风格但更友好）
 *   edit /path/file  打开文件（没有就新建），操作 MFS。
 * 缓冲走 kmalloc（不占 BSS）：200 行 × 每行 120 字符 ≈ 24KB 一块；
 * 保存时再 kmalloc 一块拼接缓冲，用完即还。
 * 命令：/l 带行号列出  /d n 删第 n 行  /c n 改写第 n 行
 *       /w 存盘（过 disk_write_ok 身份闸）  /q 退出（脏了警告）
 *       /q! 强退  /h 帮助；直接打字回车 = 追加一行（空行也算）。
 * 整个会话 sched_hold(1) 包住（BSP 别的任务插不进来），
 * 再开 hb_quiet 静音闸（AP 上的心跳也闭嘴），画面干干净净。
 * ============================================================ */
#define EDIT_MAX_LINES 200
#define EDIT_LINE_MAX  120

static char edit_path[128];
static int  edit_dirty;

/* 编辑器专用读行：\n 结束、\b 回删回显、忽略控制键和方向键，
 * 行上限 120。返回长度。 */
static int edit_readline(char *buf, int max) {
    int n = 0;
    for (;;) {
        int c = kbd_getchar();
        if (c < 0) { asm volatile("hlt"); continue; }
        if (c == '\n') { console_putc('\n'); buf[n] = 0; return n; }
        if (c == '\b') { if (n) { n--; console_puts("\b \b"); } continue; }
        if (c == 1 || c == 2) continue;          /* 方向键 ↑↓ 不收 */
        if (c < 32) continue;                    /* 其余控制键忽略 */
        if (n < max - 1) { buf[n++] = (char)c; console_putc((char)c); }
    }
}

static void edit_help(void) {
    printf("%s", L("edit: type + Enter = append line (empty ok)\n",
                   "edit: 直接打字回车 = 追加一行（空行也算）\n"));
    printf("%s", L("  /l list  /d n delete  /c n rewrite  /w save\n",
                   "  /l 列出  /d n 删行   /c n 改写     /w 存盘\n"));
    printf("%s", L("  /q quit  /q! force   /h help\n",
                   "  /q 退出  /q! 强退    /h 帮助\n"));
}

static void edit_run(const char *path) {
    if (!path || !path[0]) { printf("usage: edit /path/file\n"); return; }
    int pl = 0;
    while (path[pl] && pl < (int)sizeof(edit_path) - 1) { edit_path[pl] = path[pl]; pl++; }
    edit_path[pl] = 0;

    char *lines = kmalloc(EDIT_MAX_LINES * (EDIT_LINE_MAX + 1));
    if (!lines) { printf("edit: out of memory\n"); return; }
    int nlines = 0;

    /* 载入已有文件（没有就当新建） */
    char *tmp = kmalloc(32768);
    if (tmp) {
        int n = mfs_read_file(edit_path, tmp, 32768 - 1);
        if (n >= 0) {
            tmp[n] = 0;
            char *p = tmp;
            while (*p && nlines < EDIT_MAX_LINES) {
                char *dst = lines + nlines * (EDIT_LINE_MAX + 1);
                int w = 0;
                while (*p && *p != '\n' && w < EDIT_LINE_MAX) dst[w++] = *p++;
                dst[w] = 0;
                if (*p == '\n') p++;
                nlines++;
            }
            printf("edit: %s loaded (%d lines)\n", edit_path, nlines);
        } else {
            printf("edit: new file %s\n", edit_path);
        }
        kfree(tmp);
    } else {
        printf("edit: new file %s\n", edit_path);
    }

    edit_dirty = 0;
    edit_help();
    hb_quiet = 1;                     /* 心跳闭嘴，画面归编辑器 */
    sched_hold(1);                    /* BSP 调度封锁：别的任务插不进来 */

    static char inbuf[EDIT_LINE_MAX + 2];
    for (;;) {
        printf(": ");
        edit_readline(inbuf, (int)sizeof(inbuf));
        if (inbuf[0] == '/') {
            if (str_eq(inbuf, "/h")) { edit_help(); continue; }
            if (str_eq(inbuf, "/l")) {
                for (int i = 0; i < nlines; i++) {
                    /* 内核 printf 不认 %3d 宽度（%3 走 default 打 ?，%s
                     * 还会把行号当指针解引用），行号右对齐手动补空格 */
                    int ln = i + 1;
                    const char *txt = lines + i * (EDIT_LINE_MAX + 1);
                    if (ln < 10) printf("  %d| %s\n", ln, txt);
                    else if (ln < 100) printf(" %d| %s\n", ln, txt);
                    else printf("%d| %s\n", ln, txt);
                }
                printf("-- %d lines%s\n", nlines, edit_dirty ? " (unsaved)" : "");
                continue;
            }
            if ((inbuf[1] == 'd' || inbuf[1] == 'c') && (inbuf[2] == ' ' || inbuf[2] == 0)) {
                char *p = inbuf + 2;
                while (*p == ' ') p++;
                int k = atoi_simple(p);
                if (k < 1 || k > nlines) { printf("edit: no line %d\n", k); continue; }
                if (inbuf[1] == 'd') {                 /* /d n：删第 n 行，后面整体上移 */
                    for (int i = k - 1; i < nlines - 1; i++) {
                        char *a = lines + i * (EDIT_LINE_MAX + 1);
                        char *b = lines + (i + 1) * (EDIT_LINE_MAX + 1);
                        int w = 0;
                        while (b[w]) { a[w] = b[w]; w++; }
                        a[w] = 0;
                    }
                    nlines--;
                    edit_dirty = 1;
                    printf("edit: line %d deleted\n", k);
                } else {                               /* /c n：改写第 n 行 */
                    char *dst = lines + (k - 1) * (EDIT_LINE_MAX + 1);
                    printf("old: %s\nnew: ", dst);
                    edit_readline(inbuf, (int)sizeof(inbuf));
                    int w = 0;
                    while (inbuf[w]) { dst[w] = inbuf[w]; w++; }
                    dst[w] = 0;
                    edit_dirty = 1;
                    printf("edit: line %d rewritten\n", k);
                }
                continue;
            }
            if (str_eq(inbuf, "/w")) {
                if (!disk_write_ok()) {
                    printf("%s", L("edit: permission denied (need root or uid 1000)\n",
                                   "edit: 没有权限：存盘要 root 或 uid 1000\n"));
                    continue;
                }
                char *out = kmalloc(EDIT_MAX_LINES * (EDIT_LINE_MAX + 2));
                if (!out) { printf("edit: out of memory (save)\n"); continue; }
                int len = 0;
                for (int i = 0; i < nlines; i++) {
                    char *src = lines + i * (EDIT_LINE_MAX + 1);
                    while (*src) out[len++] = *src++;
                    out[len++] = '\n';
                }
                int r = mfs_write_file(edit_path, out, (u32)len);
                kfree(out);
                if (r == 0) { edit_dirty = 0; printf("edit: %s saved (%d B)\n", edit_path, len); }
                else if (r == -2) printf("edit: file too big\n");
                else if (r == -3) printf("edit: that's a directory\n");
                else if (r == -4) printf("edit: inode table full\n");
                else printf("edit: write failed (%d)\n", r);
                continue;
            }
            if (str_eq(inbuf, "/q!")) break;
            if (str_eq(inbuf, "/q")) {
                if (edit_dirty) {
                    printf("edit: unsaved changes! /w to save, /q! to discard\n");
                    continue;
                }
                break;
            }
            printf("edit: unknown command (try /h)\n");
            continue;
        }
        /* 普通行：追加（空行也追加） */
        if (nlines >= EDIT_MAX_LINES) { printf("edit: buffer full (%d lines)\n", EDIT_MAX_LINES); continue; }
        char *dst = lines + nlines * (EDIT_LINE_MAX + 1);
        int w = 0;
        while (inbuf[w]) { dst[w] = inbuf[w]; w++; }
        dst[w] = 0;
        nlines++;
        edit_dirty = 1;
    }

    sched_hold_release();
    hb_quiet = 0;
    kfree(lines);
    printf("edit: bye\n");
}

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
            printf("　　　重定向：命令 > /文件 存盘　>> 追加　< 文件喂输入\n");
            printf("　　　alias 名字=命令（别名）beep [Hz] [ms]（喇叭）\n");
            printf("　　　ls2 put2 get2（第二块盘）\n");
            printf("　　　mfs mls mcat mwrite mmkdir mrm（磁盘文件系统，重启还在）\n");
            printf("　　　edit /文件（文本编辑器：/l /d n /c n /w /q /h）\n");
            printf("　　　net dhcp ping ping6 dns <name>（网络）\n");
            printf("　　　ip <a.b.c.d> nat say（路由/聊天）\n");
            printf("　　　web <网址>（文本浏览器）\n");
            printf("　　　linux（跑 Linux 程序：兼容层已开，需 su 1000）\n");
            printf("　　　linux2（跑 glibc 编译的 C 程序）\n");
            printf("　　　linux3（glibc 交互程序：能打字回答）\n");
            printf("　　　linux4（glibc 进程演示：fork/exec/wait/kill）\n");
            printf("　　　linux5（glibc 文件演示：fopen 读写 MFS）\n");
            printf("　　　linux6（动态链接演示：ld.so 现场找库链接）\n");
            printf("　　　linux7（glibc 网络演示：socket 真上网）\n");
            printf("　　　linux8（glibc 管道演示：pipe/fork/dup2/exec）\n");
            printf("　　　linux10（glibc 目录演示：mkdir/rename/readdir）\n");
            printf("　　　linux11（glibc 环境变量演示：getenv/execve envp）\n");
            printf("　　　linux12（glibc 信号演示：sigaction/kill/阻塞补投）\n");
            printf("　　　linux13（glibc 终端模式：不回显/逐字符/Ctrl+C）\n");
            printf("　　　linux14（glibc dlopen：运行时加载插件）\n");
            printf("　　　linuxsch（glibc 调度器演示：wait4 真等 + futex 点名唤醒）\n");
            printf("　　　linuxff（glibc 火狐地基验收：robust futex/inotify/memfd）\n");
            printf("　　　（linux 系列和 busybox 都要 su 1000：核心服务身份）\n");
            printf("　　　export NAME=value / env（环境变量）\n");
            printf("　　　busybox <工具> [参数]（musl 工具箱：busybox ls /）\n");
            printf("　　　web <url>（文本浏览器）\n");
            printf("　　　tls13h <ip|域名> [端口]（TLS 1.3 真握手 HTTPS GET）\n");
            printf("　　　https <域名>[/<路径>] [存盘文件]（HTTPS 一条龙）\n");
            printf("　　　wget <url> <file>（下载文件存盘）\n");
            printf("　　　serve（当网站）cast（投屏，需 su 1000）\n");
            printf("　　　cloud（云端模型接入，需 su 1000：核心服务）\n");
            printf("　　　install <lba|/文件> <名字>（装成命令）\n");
            printf("　　　desktop（桌面）lang <cn|en>（语言）\n");
            printf("　　　shstk（影子栈：抓返回地址篡改，当场演示）\n");
            printf("　　　py（拼音输入：空格出候选，数字选字）\n");
            printf("　　　whoami su [1000|2000] exit passwd pwinfo（用户）\n");
            printf("　　　　v1.58 起开机自动进入 uid 1000（核心服务开箱即用）\n");
            printf("　　　　su=root（密码走盘上记录）；su 1000=系统服务（密码 XHG）\n");
            printf("　　　　su 2000=调试（免密）；exit 退回普通用户\n");
            printf("要 root 的命令：save put2 wpoke passwd\n");
            printf("系统文件（[sys]）只读、删不掉；普通文件人人能删\n");
        } else {
            printf("commands: help clear echo uptime ticks tasks\n");
            printf("          mem alloc <n> free <i> send <t> recv\n");
            printf("          ls write <f> <t> read <f> del <f> run\n");
            printf("          save <f> load <f> script <f> spawn art\n");
            printf("          kill <n> prio <n> <1-5> wpoke\n");
            printf("          count grep (pipe: cmd | cmd)\n");
            printf("          redirect: cmd > /file save  >> append  < feed input\n");
            printf("          alias name=command   beep [Hz] [ms] (speaker)\n");
            printf("          ls2 put2 <f> get2 <f> (2nd disk)\n");
            printf("          mfs mls mcat mwrite mmkdir mrm (disk fs, survives reboot)\n");
            printf("          edit /file (text editor: /l /d n /c n /w /q /h)\n");
            printf("          net dhcp ping ping6 dns <name> (network)\n");
            printf("          ip <a.b.c.d> nat (router)\n");
            printf("          say <message> (chat over NAT)\n");
            printf("          web <url> (text web browser)\n");
            printf("          wget <url> <file> (download to MFS)\n");
            printf("          serve (web server) cast (screen cast, su 1000 first)\n");
            printf("          cloud (cloud model access, su 1000 first: core service)\n");
            printf("          tls13h <ip|domain> [port] (TLS 1.3 real handshake)\n");
            printf("          https <host>[/<path>] [outfile] (HTTPS all-in-one)\n");
            printf("          install <lba|/file> <name> (register a command)\n");
            printf("          linux (run a real Linux ELF)\n");
            printf("          linux2 (run a glibc-compiled C program)\n");
            printf("          linux3 (glibc interactive: type your name)\n");
            printf("          linux4 (glibc processes: fork/exec/wait/kill)\n");
            printf("          linux5 (glibc files: fopen on MFS)\n");
            printf("          linux6 (dynamic linking: ld.so at work)\n");
            printf("          linux7 (glibc networking: real sockets)\n");
            printf("          linux8 (glibc pipes: pipe/fork/dup2/exec)\n");
            printf("          linux10 (glibc dirs: mkdir/rename/readdir)\n");
            printf("          linux11 (glibc env: getenv/execve envp)\n");
          printf("          linux12 (glibc signals: sigaction/kill/mask)\n");
          printf("          linux13 (glibc termios: echo/canon/isig)\n");
          printf("          linux14 (glibc dlopen: runtime plugins)\n");
          printf("          linuxsch (glibc scheduler demo: real wait4 + futex wake)\n");
            printf("          (linux series and busybox need uid 1000: su 1000 first)\n");
            printf("          export NAME=value / env (environment)\n");
            printf("          busybox <applet> [args] (musl toolbox: busybox ls /)\n");
            printf("          desktop (antiX-style GUI)\n");
            printf("          py (pinyin input: space=candidates, digit=pick)\n");
            printf("          lang <cn|en> whoami su [1000|2000] exit passwd pwinfo\n");
            printf("          su=root; su 1000=system services (pw XHG); su 2000=debug (no pw)\n");
            printf("          root only: save put2 wpoke passwd\n");
            printf("          [sys] files read-only; normal files deletable by all\n");
        }
    } else if (str_eq(line, "post")) {
        printf(L("POST re-run (light check, user memory untouched)\n",
                 "POST 重跑（浅检，不碰用户区内存）\n"));
        post_run(0);
    } else if (str_eq(line, "xhgsum")) {
        /* v1.34：给 MFS 文件算 XHG Turbo X 指纹（自研哈希第一次上岗） */
        if (!arg || !arg[0]) { printf("usage: xhgsum <file>\n"); return; }
        u8 d[32];
        int r = xhg_hash_file(arg, d);
        if (r == -1) { printf("xhgsum: no such file: %s\n", arg); return; }
        if (r == -2) { printf("xhgsum: read error\n"); return; }
        printf("XHG-TurboX (%s) = ", arg);
        for (int i = 0; i < 32; i++) printf("%x%x", d[i] >> 4, d[i] & 0xF);
        printf("\n");
    } else if (str_eq(line, "tls13")) {
        /* v1.41：内核 TLS 1.3 骨架自测（X25519/HKDF/ChaCha20/Poly1305/AEAD）
           v1.44：追加 X.509 验签自测（根自签 KAT + 公钥锚 + 篡改必败） */
        printf("tls13: running self-test (RFC 7748/8439/5869 vectors)...\n");
        int tr = tls13_selftest();
        tr += x509_selftest();
        if (tr == 0) printf("tls13: ALL PASS (13 checks)\n");
        else         printf("tls13: FAIL (%d)\n", tr);
    } else if (str_eq(line, "tls13h")) {
        /* v1.42：内核 TLS 1.3 真握手——对真实 HTTPS 服务器完成
           ClientHello→证书→Finished→GET→收响应，全程自研密码栈 */
        if (!arg || !arg[0]) { printf("usage: tls13h <ip|domain> [port] [host]\n"); return; }
        char *ports = split_arg(arg);
        char *host = (ports && ports[0]) ? split_arg(ports) : 0;
        u32 ip;
        if (net_parse_ip(arg, &ip) != 0) {
            printf("tls13h: DNS %s ...\n", arg);
            int r = net_dns(arg);
            if (r != 0) { printf("tls13h: DNS failed (%d), run 'dhcp' first?\n", r); return; }
            ip = net_dns_ip();
            printf("tls13h: %s is %d.%d.%d.%d\n", arg,
                   ip >> 24, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF);
        }
        u16 port = 443;
        if (ports && ports[0]) port = (u16)atoi_simple(ports);
        const char *sni = (host && host[0]) ? host : arg;
        char req[288];
        int qlen = 0;
        const char *p1 = "GET / HTTP/1.0\r\nHost: ";
        const char *p2 = "\r\nUser-Agent: XHG-OS/1.51 tls13\r\n\r\n";
        for (const char *p = p1; *p && qlen < 280; p++) req[qlen++] = *p;
        for (const char *p = sni; *p && qlen < 280; p++) req[qlen++] = *p;
        for (const char *p = p2; *p && qlen < 287; p++) req[qlen++] = *p;
        /* v1.44：响应缓冲搬进内核堆（8192 静态数组挤爆 BSS，见 CHANGELOG） */
        u8 *resp = kmalloc(8192);
        if (!resp) { printf("tls13h: no heap for resp\n"); return; }
        u32 rlen = 0;
        printf("tls13h: TLS 1.3 handshake to %d.%d.%d.%d:%d ...\n",
               ip >> 24, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF, port);
        int rc = tls13_client(ip, port, sni, req, qlen, resp, 8192, &rlen);
        kfree(resp);
        if (rc) { printf("tls13h: FAILED (%d)\n", rc); return; }
        printf("tls13h: OK, %d bytes:\n", rlen);
        u32 n = rlen < 600 ? rlen : 600;
        for (u32 i = 0; i < n; i++) console_putc((char)resp[i]);
        if (rlen > n) printf("\n... (%d more bytes)\n", rlen - n);
    } else if (str_eq(line, "https")) {
        /* v1.43：HTTPS 一体化命令——DNS + 内核 TLS 1.3 + GET 一条龙。
           https example.com/             打印状态行 + 头部 + 正文预览
           https example.com/page e.html  正文存进 MFS（mcat 看） */
        if (!arg || !arg[0]) {
            printf("%s", L("usage: https <host>[/<path>] [outfile]\n",
                           "用法：https <域名>[/<路径>] [存盘文件]\n"));
            return;
        }
        char *outfile = split_arg(arg);      /* arg 截成 URL，第二词是存盘名 */
        if (str_head(arg, "https://")) {     /* 剥前缀（内核只会加密着说） */
            char *s = arg + 8;
            int i = 0;
            do { arg[i] = s[i]; } while (s[i++]);
        }
        static char hhost[160], hpath[160];
        int hl = 0;
        char *p = arg;
        while (*p && *p != '/' && hl < (int)sizeof hhost - 1) hhost[hl++] = *p++;
        hhost[hl] = 0;
        if (*p == '/') {
            int pl = 0;
            while (*p && pl < (int)sizeof hpath - 1) hpath[pl++] = *p++;
            hpath[pl] = 0;
        } else { hpath[0] = '/'; hpath[1] = 0; }
        u16 hport = 443;
        for (int i = 0; i < hl; i++)
            if (hhost[i] == ':') {           /* host:port 写法 */
                hhost[i] = 0;
                hport = (u16)atoi_simple(hhost + i + 1);
                break;
            }
        if (!hhost[0]) { printf("https: bad url\n"); return; }
        static char hreq[512];
        int hqlen = 0;
        sappend(hreq, &hqlen, (int)sizeof hreq, "GET ");
        sappend(hreq, &hqlen, (int)sizeof hreq, hpath);
        sappend(hreq, &hqlen, (int)sizeof hreq, " HTTP/1.0\r\nHost: ");
        sappend(hreq, &hqlen, (int)sizeof hreq, hhost);
        sappend(hreq, &hqlen, (int)sizeof hreq,
                "\r\nUser-Agent: XHG-OS/1.51 https\r\n\r\n");
        /* v1.50：带存盘名走流式——正文边收边写 MFS（双间接扩容后
           上限 3MB），resp 只留头部。预览和存盘共用一条连接做不到，
           存盘模式就不打印头部了 */
        if (outfile && outfile[0]) {
            u32 blen = 0;
            int sst = 0;
            printf("https: %s:%d%s ... (streaming -> %s)\n",
                   hhost, hport, hpath, outfile);
            int src = web_https_save(hhost, hport, hreq, (u32)hqlen,
                                     outfile, &blen, &sst);
            if (src == 1) {
                printf("https: HTTP status %d (expected 200)\n", sst);
                return;
            }
            if (src == 7) { printf("https: DNS failed, run 'dhcp' first?\n"); return; }
            if (src) { printf("https: save failed (%d)\n", src); return; }
            printf("https: HTTP %d, body -> %s (%d bytes, mcat 看)\n",
                   sst, outfile, (int)blen);
            return;
        }
        /* v1.48：响应缓冲从 4KB 静态 BSS 搬进内核堆并扩到 64KB——
           BSS 紧张（0xA0000 红线）但堆有约 1.94MB；64KB 收满即停，
           超大正文仍会截断（要全文落盘用「https ... 存盘名」流式模式） */
        u8 *hresp = kmalloc(65536);
        if (!hresp) { printf("https: no heap for resp\n"); return; }
        u32 hrlen = 0;
        int hstatus = 0;
        printf("https: %s:%d%s ...\n", hhost, hport, hpath);
        int hrc = tls13_http(hhost, hport, hreq, hqlen,
                             hresp, 65536, &hrlen, &hstatus);
        if (hrc == -7) { kfree(hresp); printf("https: DNS failed, run 'dhcp' first?\n"); return; } /* TLS13_E_DNS */
        if (hrc) { kfree(hresp); printf("https: FAILED (%d)\n", hrc); return; }
        printf("https: HTTP %d, %d bytes\n", hstatus, hrlen);
        if (hrlen == 65536)
            printf("https: WARNING buffer full, body may be truncated\n");
        u32 hbody = 0;                       /* 头部/正文以空行分界 */
        for (u32 i = 0; i + 3 < hrlen; i++)
            if (hresp[i] == 13 && hresp[i+1] == 10 &&
                hresp[i+2] == 13 && hresp[i+3] == 10) { hbody = i + 4; break; }
        u32 hshow = hbody ? hbody : (hrlen < 500 ? hrlen : 500);
        for (u32 i = 0; i < hshow; i++) console_putc((char)hresp[i]);
        console_putc('\n');
        if (outfile && outfile[0]) {
            if (!hbody) { printf("https: no body to save\n"); return; }
            int wr = mfs_write_file(outfile, hresp + hbody, hrlen - hbody);
            if (wr == 0) printf("https: body -> %s (%d bytes, mcat 看)\n",
                                outfile, hrlen - hbody);
            else printf("https: save failed (%d)\n", wr);
        } else {
            u32 blen = hrlen - hbody;
            u32 bn = blen < 600 ? blen : 600;
            for (u32 i = 0; i < bn; i++) console_putc((char)hresp[hbody + i]);
            if (blen > bn)
                printf("\n... (%d more bytes, 'https %s/%s out.html' 存盘看全文)\n",
                       blen - bn, hhost, hpath + 1);
        }
        kfree(hresp);                        /* v1.48：堆缓冲用完即还 */
    } else if (str_eq(line, "wxtest")) {
        /* v1.34：W^X 验收——程序故意写自己的代码页，看锁拦不拦 */
        u64 entry = elf_load_disk(WX_TEST_LBA);
        if (!entry) { printf("wxtest: bad or unsupported ELF\n"); return; }
        printf("wxtest: program will write to its own code page...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "clear")) {
        console_clear();
    } else if (str_eq(line, "uptime")) {
        u32 cs = sys_ticks % 100;
        printf(L("uptime: %d.%d%d s\n", "开机：%d.%d%d 秒\n"), sys_ticks / 100, cs / 10, cs % 10);
    } else if (str_eq(line, "ticks")) {
        printf(L("ticks: %d (100 per second)\n", "心跳：%d（每秒 100 下）\n"), sys_ticks);
    } else if (str_eq(line, "kaslr")) {
        /* v1.61：看内核这次开机搬到了哪个物理坑位 */
        u64 p = vm_kaslr_base();
        if (p)
            printf(L("kaslr: kernel at physical %x\n", "KASLR：内核物理基址 %x\n"), p);
        else
            printf("%s", L("kaslr: disabled\n", "KASLR：未启用\n"));
    } else if (str_eq(line, "smp")) {
        /* v1.62：看 SMP 多核状态 */
        smp_status();
    } else if (str_eq(line, "shstk")) {
        /* v1.64：影子栈——报家底 + 良性对账 + 放出攻击任务当场演示 */
        shstk_status();
        shstk_demo();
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
        /* v1.34：裸程序没有 ELF 段属性，手动发执行权（可写可执行，
           ring 0 演示程序要往自己的数据区写东西） */
        vm_user_reset();
        vm_user_protect(PROG_ADDR, PROG_SECT * 512, 1, 1);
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
        sched_hold_release();                /* v1.29：程序执行期间别封调度器 */
        enter_user(entry, USER_STACK_TOP);   /* exit 时 iret 回到下一行 */
        return;
    } else if (str_eq(line, "linux")) {
        /* v1.12：跑真正的 Linux 静态 ELF（syscall 指令 + 兼容层翻译官）。
           程序还是那个能在真 Linux 上直接跑的程序，只是系统调用
           被翻译官接住，翻成 MiniOS 的服务。 */
        if (!compat_uid_ok()) return;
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
        /* v1.47：裸 linux 不走 linux_exec，主进程一直没人登记——
           开机后第一条 linux 的 exit 在 proc_cur_is_main() 落空，
           进 proc_child_exit 僵尸循环，shell 永久卡死（老回归
           恰好先跑 linux2 把坑盖住，回归重排后现形）。 */
        proc_create_main();
        printf("loading Linux program (compat layer on)...\n");
        sched_hold_release();                /* v1.29：程序执行期间别封调度器 */
        enter_user(entry, USER_STACK_TOP);   /* exit 时经翻译官回到下一行 */
        return;
    } else if (str_eq(line, "linux2")) {
        /* v1.13：跑 gcc 编译的 glibc 静态 C 程序（真·glibc！）。
           程序 700KB+，堆装不下，走流式装载边读盘边装；
           glibc 启动要 brk（堆）+ arch_prctl（TLS）+ auxv 栈，
           翻译官 v1.13 都接住了。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROG2_LBA);
        if (!entry) { printf("linux2: bad or unsupported ELF\n"); return; }
        printf("loading glibc program (compat layer v1.13)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linux3")) {
        /* v1.17：兼容层第三级验收——glibc 交互程序。
           新增：真 mmap（大块内存）、read(0) 键盘输入、
           uname/getpid/clock_gettime 等一批系统调用。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROG3_LBA);
        if (!entry) { printf("linux3: bad or unsupported ELF\n"); return; }
        printf("loading glibc interactive program (compat layer v1.17)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linux4")) {
        /* v1.18：进程家族验收——glibc 程序里 fork/exec/wait/kill。
           fork 出的子进程有独立页表和内核栈，调度器按进程切换；
           wait 阻塞等子进程，kill 发致命信号了断。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROG4_LBA);
        if (!entry) { printf("linux4: bad or unsupported ELF\n"); return; }
        printf("loading glibc process demo (fork/exec/wait/signal)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linux5")) {
        /* v1.19：fd/VFS 验收——glibc 程序里 fopen/fprintf/fgets。
           程序以为在跟 Linux 内核要文件，翻译官把 open/read/write
           翻成 MiniOS 的 fd 表 + VFS + MFS 磁盘文件系统。 */
        if (!compat_uid_ok()) return;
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
        if (!compat_uid_ok()) return;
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
    } else if (str_eq(line, "linuxm")) {
        /* v1.72：系统级 glibc 运行时验收——程序 DT_NEEDED 同时带
           libc.so.6 和 libm.so.6，ld.so 按库搜索路径把两个库都找齐。
           libm 命中 vfs libtab（/lib 任意路径按文件名认领）。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGMATH_LBA);
        if (!entry) { printf("linuxm: bad or unsupported ELF\n"); return; }
        if (!elf_has_interp) {
            printf("linuxm: not a dynamic ELF (no PT_INTERP)\n");
            return;
        }
        printf("interp: %s\n", elf_interp_path);
        u64 ientry = elf_load_interp(RAW_LD_LBA, INTERP_BASE);
        if (!ientry) { printf("linuxm: interp load failed\n"); return; }
        linux_prog_entry = entry;
        linux_interp_base = INTERP_BASE;
        printf("loading dynamic program (libc + libm via search path)...\n");
        linux_exec(ientry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "ffx") || (line[0]=='f'&&line[1]=='f'&&line[2]=='x'&&line[3]==' ')) {
        /* v1.79：从 disk3 火狐仓装 firefox-bin。主程序和 ld.so 都在
           仓里（/ffx/ 表驱动），elf_src_disk=2 让 elf.c 走 ffstore
           流读；库的运行期 open 由 vfs 的 /ffx/ 分支接。
           v1.81：真 argv——argv[0]=/ffx/firefox-bin（firefox 靠它找
           dependentlibs.list），参数默认 --version（M6a：动态链接 +
           main 启动，不开显示不碰 X）。 */
        if (!compat_uid_ok()) return;
        {
            struct ff_ent *e = ffstore_lookup("/ffx/firefox-bin");
            if (!e) { printf("ffx: firefox-bin not in ffstore (disk3 packed?)\n"); return; }
            elf_src_disk = 2;
            u64 entry = elf_load_disk_sl(e->lba, 0);
            if (!entry) { elf_src_disk = 0; printf("ffx: bad or unsupported ELF\n"); return; }
            if (!elf_has_interp) { elf_src_disk = 0; printf("ffx: not a dynamic ELF (no PT_INTERP)\n"); return; }
            printf("interp: %s\n", elf_interp_path);
            struct ff_ent *le = ffstore_lookup("/ffx/lib64/ld-linux-x86-64.so.2");
            if (!le) { elf_src_disk = 0; printf("ffx: ld-linux not in ffstore\n"); return; }
            u64 ientry = elf_load_interp(le->lba, INTERP_BASE);
            elf_src_disk = 0;
            if (!ientry) { printf("ffx: interp load failed\n"); return; }
            linux_prog_entry = entry;
            linux_interp_base = INTERP_BASE;
            /* v1.81：真 argv。带参数就透传（ffx --version / ffx -h），
               不带默认 --version。 */
            linux_argv[0] = "/ffx/firefox-bin";
            linux_argv[1] = (arg && *arg) ? arg : "--version";
            linux_argc = 2;
            /* v1.82：exe 路径记账——firefox-bin 靠 readlink("/proc/self/exe")
               定位应用目录（argv[0] 骗不过它），内核必须替它答上来。
               v1.83：改写 pending 账本——直接写 proc_cur()->exe_path 会被
               linux_exec → proc_create_main 的清账一行抹掉（写早了）。 */
            {
                const char *ep = "/ffx/firefox-bin";
                int ei = 0;
                for (; ep[ei] && ei < 62; ei++) proc_pending_exe[ei] = ep[ei];
                proc_pending_exe[ei] = 0;
            }
            /* v1.84：HOME 环境变量——v6 实测 firefox-bin 过了 XPCOM
               装库（NFILE 512 生效），下一堵点是 "Could not determine
               HOME directory" exit 1：glibc 侧 getenv("HOME") 拿不到。
               用户 export 过就用用户的，没设过才补。 */
            if (!linux_env_get("HOME")) linux_env_set("HOME", "/ffx");
            printf("loading firefox-bin from disk3 (%u bytes, ld.so does the linking)...\n", e->size);
            linux_exec(ientry, elf_brk_end, elf_phdr_va, elf_phnum);
            linux_argc = 0;
        }
        return;
    } else if (str_eq(line, "linux7")) {
        /* v1.21：网络验收——glibc 程序里 socket/connect/send/recv。
           程序以为在跟 Linux 内核要网络，翻译官把 socket 四件套
           翻成 MiniOS 自己的 TCP 栈（e1000 网卡 + QEMU user-net）。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGNET_LBA);
        if (!entry) { printf("linux7: bad or unsupported ELF\n"); return; }
        printf("loading glibc network demo (socket/connect/send/recv)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linux8")) {
        /* v1.22：管道验收——glibc 程序里 pipe/fork/dup2/exec，
           子进程把 stdout 接到管道上再 exec /bin/hello，
           父进程读管道收全部输出。顺带验 nanosleep。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGPIPE_LBA);
        if (!entry) { printf("linux8: bad or unsupported ELF\n"); return; }
        printf("loading glibc pipe demo (pipe/fork/dup2/exec + nanosleep)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linux10")) {
        /* v1.25：目录操作验收——glibc 程序里 mkdir/rename/stat/
           unlink/rmdir/opendir+readdir 全流程，兼容层目录补齐的验收 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGFS_LBA);
        if (!entry) { printf("linux10: bad or unsupported ELF\n"); return; }
        printf("loading glibc dir/file demo (mkdir/rename/readdir)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "busybox") || str_eq(line, "linux9")) {
        /* v1.25：busybox——Alpine 的静态 musl 工具箱（ls/mkdir/cat…）。
           busybox ls / 这种带参数的：把参数拆好填进 linux_argv，
           兼容层搭栈时逐个拷给程序（真 argv！）。 */
        if (!compat_uid_ok()) return;
        char *argvs[8];
        int argc_ = 0;
        argvs[argc_++] = line;               /* argv[0] = "busybox" 自己 */
        char *p2 = arg;
        while (p2 && *p2 && argc_ < 8) {
            while (*p2 == ' ') p2++;         /* 多余空格跳过 */
            if (!*p2) break;
            argvs[argc_++] = p2;
            while (*p2 && *p2 != ' ') p2++;
            if (*p2) { *p2 = 0; p2++; }
        }
        for (int i = 0; i < argc_; i++) linux_argv[i] = argvs[i];
        linux_argc = argc_;
        u64 entry = elf_load_disk(LINUX_PROGBB_LBA);
        if (!entry) { printf("busybox: bad or unsupported ELF\n"); linux_argc = 0; return; }
        printf("loading busybox (musl static, real argv)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        linux_argc = 0;                      /* 用完清掉，别污染下一个程序 */
        return;
    } else if (str_eq(line, "links")) {
        /* v1.36：links——现成的开源网页渲染器（静态 musl 编译）。
           用法：links -dump <文件> 把 HTML 渲染成文本（配合 wget 用：
           wget 先把真实网页下进 MFS，links 负责渲染）。
           参数拆法与 busybox 相同。 */
        /* v1.58：用户明确要求浏览器不加门禁，links 保持应用身份人人能用 */
        char *argvs[8];
        int argc_ = 0;
        argvs[argc_++] = line;               /* argv[0] = "links" 自己 */
        char *p2 = arg;
        while (p2 && *p2 && argc_ < 8) {
            while (*p2 == ' ') p2++;
            if (!*p2) break;
            argvs[argc_++] = p2;
            while (*p2 && *p2 != ' ') p2++;
            if (*p2) { *p2 = 0; p2++; }
        }
        for (int i = 0; i < argc_; i++) linux_argv[i] = argvs[i];
        linux_argc = argc_;
        u64 entry = elf_load_disk(LINUX_PROGLINKS_LBA);
        if (!entry) { printf("links: bad or unsupported ELF\n"); linux_argc = 0; return; }
        printf("loading links (musl static, real renderer)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        linux_argc = 0;
        return;
    } else if (str_eq(line, "tls")) {
        /* v1.40：tls——musl 静态 + 内核 TLS 的 HTTPS 客户端（v1.43 起 ai 也走这里）。
           用法：tls [域名] [路径]，缺省 info.cern.ch /。
           走兼容层 socket 四件套 + 500 号 DNS 后门，完整 TLS
           握手 + 证书验证 + GET。参数拆法照抄 links。 */
        char *argvs[8];
        int argc_ = 0;
        argvs[argc_++] = line;               /* argv[0] = "tls" 自己 */
        char *p2 = arg;
        while (p2 && *p2 && argc_ < 8) {
            while (*p2 == ' ') p2++;
            if (!*p2) break;
            argvs[argc_++] = p2;
            while (*p2 && *p2 != ' ') p2++;
            if (*p2) { *p2 = 0; p2++; }
        }
        for (int i = 0; i < argc_; i++) linux_argv[i] = argvs[i];
        linux_argc = argc_;
        u64 entry = elf_load_disk(LINUX_PROGTLS_LBA);
        if (!entry) { printf("tls: bad or unsupported ELF\n"); linux_argc = 0; return; }
        printf("loading tls_test (musl static + kernel TLS)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        linux_argc = 0;
        return;
    } else if (str_eq(line, "ai")) {
        /* v1.40：ai——GLM 聊天骨架。`ai 问题...` → TLS 连
           open.bigmodel.cn → POST chat/completions → 抠回答。
           密钥走 env AIK 或 /aik.txt，不进代码。参数拆法照抄 tls。 */
        if (!compat_uid_ok()) return;   /* v1.58：核心服务身份（原应用身份取消） */
        char *argvs[16];
        int argc_ = 0;
        argvs[argc_++] = line;               /* argv[0] = "ai" 自己 */
        char *p2 = arg;
        while (p2 && *p2 && argc_ < 16) {
            while (*p2 == ' ') p2++;
            if (!*p2) break;
            argvs[argc_++] = p2;
            while (*p2 && *p2 != ' ') p2++;
            if (*p2) { *p2 = 0; p2++; }
        }
        for (int i = 0; i < argc_; i++) linux_argv[i] = argvs[i];
        linux_argc = argc_;
        u64 entry = elf_load_disk(LINUX_PROGAI_LBA);
        if (!entry) { printf("ai: bad or unsupported ELF\n"); linux_argc = 0; return; }
        printf("loading ai (musl static + kernel TLS)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        linux_argc = 0;
        return;
    } else if (str_eq(line, "cloud")) {
        /* v1.55：云端模型接入——核心服务，uid 1000 专属（与 cast/兼容层
           同一规矩：普通用户和 root 都拒）。底层复用 ai 程序（内核 TLS
           直连 GLM），门禁在 shell 这层把住；v1.58 起 ai 同样挂门禁。 */
        if (!compat_uid_ok()) return;
        char *argvs[16];
        int argc_ = 0;
        argvs[argc_++] = line;               /* argv[0] = "cloud" 自己 */
        char *p2 = arg;
        while (p2 && *p2 && argc_ < 16) {
            while (*p2 == ' ') p2++;
            if (!*p2) break;
            argvs[argc_++] = p2;
            while (*p2 && *p2 != ' ') p2++;
            if (*p2) { *p2 = 0; p2++; }
        }
        for (int i = 0; i < argc_; i++) linux_argv[i] = argvs[i];
        linux_argc = argc_;
        u64 entry = elf_load_disk(LINUX_PROGAI_LBA);
        if (!entry) { printf("cloud: bad or unsupported ELF\n"); linux_argc = 0; return; }
        printf("cloud: core service (uid 1000), loading model client (kernel TLS)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        linux_argc = 0;
        return;
    } else if (str_eq(line, "aiagent")) {
        /* v1.59：AI 自己敲终端——云端 GLM 自主输命令、看结果、接着干 */
        if (!compat_uid_ok()) return;
        if (!arg || !arg[0]) { printf("usage: aiagent <目标>\n"); return; }
        ai_agent_run(arg);
        return;
    } else if (str_eq(line, "wall")) {
        /* v1.59：换壁纸（0=默认渐变，1..10=MFS /wp/n.raw） */
        if (!arg || !arg[0]) { printf("usage: wall <0-10>\n"); return; }
        int n = atoi_simple(arg);
        int r = desktop_wallpaper(n);
        if (r == 0) printf("wall: %s %d%s\n", n > 0 ? "loaded /wp/" : "gradient",
                           n, n > 0 ? ".raw" : "");
        else if (r == -1) printf("wall: /wp/%d.raw not found or too small\n", n);
        else if (r == -2) printf("wall: out of memory\n");
        else printf("wall: bad number\n");
        return;
    } else if (str_eq(line, "linux14")) {
        /* v1.32：dlopen 验收——动态程序运行时让 ld.so 加载 /plugin.so
           （rawtab 裸盘登记），dlsym 拿函数调用，dlclose 收尾；
           错误路径（不存在的 .so 返回 NULL + dlerror）一并演示。
           加载流程与 linux6 相同：内核装主程序 + ld.so，链接交给 ld.so。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGDLOPEN_LBA);
        if (!entry) { printf("linux14: bad or unsupported ELF\n"); return; }
        if (!elf_has_interp) {
            printf("linux14: not a dynamic ELF (no PT_INTERP)\n");
            return;
        }
        u64 ientry = elf_load_interp(RAW_LD_LBA, INTERP_BASE);
        if (!ientry) { printf("linux14: interp load failed\n"); return; }
        linux_prog_entry = entry;
        linux_interp_base = INTERP_BASE;
        printf("loading glibc dlopen demo (runtime plugin loading)...\n");
        linux_exec(ientry, elf_brk_end, elf_phdr_va, elf_phnum);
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
        if (!disk_write_ok()) { printf("%s", L("mmkdir: permission denied (su first)\n",
                                               "没有权限：建目录要 root 或 uid 1000\n")); return; }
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
        if (!disk_write_ok()) { printf("%s", L("mwrite: permission denied (su first)\n",
                                               "没有权限：写盘要 root 或 uid 1000\n")); return; }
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
        if (!disk_write_ok()) { printf("%s", L("mrm: permission denied (su first)\n",
                                               "没有权限：删除要 root 或 uid 1000\n")); return; }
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
                char lb[256];
                int m = len < 255 ? len : 255;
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
        /* v1.2+：IPv6 一条龙——喊路由器、SLAAC 领地址、ping 路由器
         * v1.39：带参数 → NDP 解析任意 v6 地址再要回音 */
        if (arg && arg[0]) {
            int r = net_ping6_to(arg);
            if (r == -1) printf("ping6: no network card\n");
            else if (r == -2) printf("ping6: no router answered (RA timeout)\n");
            else if (r == -3) printf("ping6: RA had no prefix, SLAAC failed\n");
            else if (r == -4) printf("ping6: who is %s? (NDP no answer)\n", arg);
            else if (r == -5) printf("ping6: %s is not a valid IPv6 address\n", arg);
            else if (r != 0) printf("ping6: no reply from %s\n", arg);
        } else {
            int r = net_ping6();
            if (r == -1) printf("ping6: no network card\n");
            else if (r == -2) printf("ping6: no router answered (RA timeout)\n");
            else if (r == -3) printf("ping6: RA had no prefix, SLAAC failed\n");
            else if (r != 0) printf("ping6: no reply from router\n");
        }
    } else if (str_eq(line, "dns")) {
        /* v1.3：拿域名换 IP；v1.37：不带参数报内置 DNS 库家底；
           v1.38：dns server/backup <ip> 换主备服务器（主用 10. 开头，
           备用 192. 开头） */
        if (!arg || !arg[0]) { net_dns_dump(); return; }
        if (str_head(arg, "server") || str_head(arg, "backup")) {
            int which = (arg[0] == 's') ? 0 : 1;
            char *ip = split_arg(arg);
            if (!ip || !ip[0]) {
                printf("usage: dns %s <ip>  (%s must start with %s)\n",
                       which == 0 ? "server" : "backup",
                       which == 0 ? "primary" : "backup",
                       which == 0 ? "10." : "192.");
                return;
            }
            int r = net_dns_set_server(ip, which);
            if (r == -1) printf("dns: bad address %s\n", ip);
            else if (r == -2) printf("dns: primary must start with 10.\n");
            else if (r == -3) printf("dns: backup must start with 192.\n");
            else printf("dns: %s server set to %s\n",
                        which == 0 ? "primary" : "backup", ip);
            return;
        }
        if (str_head(arg, "add")) {
            /* v1.46：dns add <name> <ip>——手工钉域名（SAN 测试/内网调试） */
            char *name = split_arg(arg);
            char *ip = name ? split_arg(name) : 0;
            if (!name || !ip || !ip[0]) {
                printf("usage: dns add <name> <ip>\n");
                return;
            }
            u32 a;
            if (net_parse_ip(ip, &a) != 0) {
                printf("dns: bad address %s\n", ip);
                return;
            }
            net_dns_cache_put(name, a);
            printf("dns: %s pinned to %d.%d.%d.%d\n", name,
                   a >> 24, (a >> 16) & 0xFF, (a >> 8) & 0xFF, a & 0xFF);
            return;
        }
        int r = net_dns(arg);
        if (r == -1) printf("dns: no network card\n");
        else if (r == -2) printf("dns: no IP yet, run 'dhcp' first\n");
        else if (r == -3) printf("dns: bad name\n");
        else if (r == -4) printf("dns: no answer (timeout)\n");
        else if (r == -7) printf("dns: %s does not exist\n", arg);
        else if (r == -6) printf("dns: no address record for %s\n", arg);
        else if (r != 0) printf("dns: server said no (code %d)\n", -5 - r);
        else {
            /* v1.39：A 记录到手后顺手问一句 AAAA（有就多打一行） */
            u8 v6[16];
            if (net_dns6(arg, v6) == 0) {
                printf("dns: %s v6 is ", arg);
                net_print_ip6(v6);
                printf(" (AAAA)\n");
            }
        }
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
    } else if (str_eq(line, "serve")) {
        /* v1.35：开门当网站——LISTEN 80，接客回主页，ESC 打烊 */
        net_httpd();
    } else if (str_eq(line, "local")) {
        /* v1.56：端侧模型接入——uid 1000 专属。人话进，命令出，
         * 翻译出来直接执行（模型替你敲键盘）。local load 只装弹不发射 */
        if (!compat_uid_ok()) return;
        if (!arg || !arg[0]) {
            /* v1.56：裸 local = 内置 demo（沙箱 sendkey 敲不进中文，
             * 用内置短语走完整翻译+执行链路验收） */
            printf("%s", "local demo: 看看有什么文件\n");
            arg = "看看有什么文件";
        }
        char *phrase = split_arg(arg);
        if (str_eq(arg, "load")) {
            if (!localai_loaded()) localai_load();
            return;
        }
        if (!phrase || !phrase[0]) phrase = arg;
        char cmd[256];
        printf("%s", L("local: thinking...\n", "local: 想着...\n"));
        if (localai_run(phrase, cmd, sizeof(cmd)) <= 0) {
            printf("%s", L("local: no command\n", "local: 没翻出命令\n"));
            return;
        }
        printf("%s", L("local: ", "local: 翻译出 "));
        printf("%s", cmd);
        printf("%s", "\n");
        run_cmd(cmd);   /* 模型替你敲回车：翻译出的命令直接执行 */
    } else if (str_eq(line, "cast")) {
        /* v1.53：投屏服务原型——uid 1000 专属（系统核心服务身份）。
         * root 也不放行：核心服务挂最小权限身份跑，这是立规矩 */
        if (!user_is_uid(1000)) {
            printf("%s", L("cast: permission denied (need uid 1000, su 1000 first)\n",
                           "cast: 需要系统服务身份（先 su 1000）\n"));
            return;
        }
        net_castd();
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
    } else if (str_eq(line, "export")) {
        /* v1.29：环境变量——export NAME=value 设/改；
           裸 export 列出全部。glibc 程序 getenv 直接读得到。
           按等号拆（不是空格）：NAME 和 value 是一个词。 */
        if (!arg || !arg[0]) {
            for (int i = 0; i < linux_env_count(); i++)
                printf("%s=%s\n", linux_env_name(i), linux_env_val(i));
            return;
        }
        char *eq = arg;
        while (*eq && *eq != '=') eq++;
        if (*eq != '=') { printf("usage: export NAME=value\n"); return; }
        *eq = 0;
        if (!arg[0] || !eq[1]) { printf("usage: export NAME=value\n"); return; }
        linux_env_set(arg, eq + 1);
        printf("export: %s=%s\n", arg, eq + 1);
    } else if (str_eq(line, "env")) {
        /* v1.29：看当前环境块（同裸 export） */
        for (int i = 0; i < linux_env_count(); i++)
            printf("%s=%s\n", linux_env_name(i), linux_env_val(i));
    } else if (str_eq(line, "linux11")) {
        /* v1.29：环境变量验收——glibc 程序里 getenv 读 shell export
           的变量，再 execve 把自己换成子进程并传新环境块。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGENV_LBA);
        if (!entry) { printf("linux11: bad or unsupported ELF\n"); return; }
        printf("loading glibc env demo (getenv/execve envp)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linux12")) {
        /* v1.30：信号补全验收——glibc 程序里 sigaction 装 handler、
           kill 触发、handler 返回继续跑、阻塞与补投递。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGSIG_LBA);
        if (!entry) { printf("linux12: bad or unsupported ELF\n"); return; }
        printf("loading glibc signal demo (sigaction/kill/sigprocmask)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linux13")) {
        /* v1.31：termios 验收——密码不回显、逐字符直读、
           Ctrl+C 被 handler 接住（真实键盘 ISIG 路径）。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGTERMIOS_LBA);
        if (!entry) { printf("linux13: bad or unsupported ELF\n"); return; }
        printf("loading glibc termios demo (echo/canon/isig)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linuxpt")) {
        /* v1.67：pthread 验收——glibc 程序里 pthread_create 两个
           线程抢一把互斥锁。底下走 clone(CLONE_VM) 建线程、
           futex 锁与 join、线程 exit 走 thread_exit。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGPT_LBA);
        if (!entry) { printf("linuxpt: bad or unsupported ELF\n"); return; }
        printf("loading glibc pthread demo (clone/futex/join)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linuxep")) {
        /* v1.67：epoll 验收——glibc 程序里 epoll_create1 挂管道
           读端，空管道 wait 回 0，写端来货 wait 回就绪项。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGEP_LBA);
        if (!entry) { printf("linuxep: bad or unsupported ELF\n"); return; }
        printf("loading glibc epoll demo (create1/ctl/wait)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linuxserv")) {
        /* v1.68：echo 服务器验收——glibc 程序里 bind/listen/
           poll 等客/accept/recv+send 回声，客人经 hostfwd 进来。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGSERV_LBA);
        if (!entry) { printf("linuxserv: bad or unsupported ELF\n"); return; }
        printf("loading glibc echo server (bind/listen/accept)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linuxpoll")) {
        /* v1.68：poll/select 验收——glibc 程序里 poll 管道、
           select 位图（底下走 pselect6），空/有货两种局面。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGPOLL_LBA);
        if (!entry) { printf("linuxpoll: bad or unsupported ELF\n"); return; }
        printf("loading glibc poll/select demo...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linuxevt")) {
        /* v1.68：eventfd/timerfd 验收——glibc 程序里计数器 fd
           挂 epoll、0.3 秒闹钟到点唤醒、read 取数。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGEVT_LBA);
        if (!entry) { printf("linuxevt: bad or unsupported ELF\n"); return; }
        printf("loading glibc eventfd/timerfd demo...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linuxtfd")) {
        /* v1.68：timerfd 裸调诊断——绕开 glibc 封装逐步打印。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGTFD_LBA);
        if (!entry) { printf("linuxtfd: bad or unsupported ELF\n"); return; }
        printf("loading timerfd raw-syscall probe...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linuxsch")) {
        /* v1.69：完整调度器验收——wait4 阻塞收尸 + futex 点名唤醒，
           子进程睡真觉、父进程等真信，不再空转烧 CPU。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGSCH_LBA);
        if (!entry) { printf("linuxsch: bad or unsupported ELF\n"); return; }
        printf("loading glibc scheduler demo (wait4 + futex)...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linuxsys")) {
        /* v1.70：兼容层四档冲刺验收——小调用全家桶 + procfs +
           相对路径/chdir，16 项全过打 sys done、退出码 42。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGSYS_LBA);
        if (!entry) { printf("linuxsys: bad or unsupported ELF\n"); return; }
        printf("loading glibc syscall+procfs demo...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linux17")) {
        /* v1.73：调用表对齐真 Linux 验收——修错号 + 373 号全覆盖，
           21 项全过打 ALL v173 done、退出码 73。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGV173_LBA);
        if (!entry) { printf("linux17: bad or unsupported ELF\n"); return; }
        printf("loading glibc syscall-table demo...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "bench")) {
        /* v1.74：性能基准——syscall/memcpy/fork/pthread/malloc 五项，
           动态 glibc 程序，给以后优化留把尺子。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGBENCH_LBA);
        if (!entry) { printf("bench: bad or unsupported ELF\n"); return; }
        printf("loading glibc benchmark...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "gdemo")) {
        /* v1.74：fbdev 图形验收——500 号系统调用查询+blit，
           用户态画渐变/彩条/圆环上屏，退出码 21。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGGFX_LBA);
        if (!entry) { printf("gdemo: bad or unsupported ELF\n"); return; }
        printf("loading glibc gfx demo...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "memtest")) {
        /* v1.74 山②：内存管理验收——匿名 mmap/文件映射/malloc 大块
           + realloc(mremap)，全过退出码 42。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGMEM_LBA);
        if (!entry) { printf("memtest: bad or unsupported ELF\n"); return; }
        printf("loading glibc mem test...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linuxff")) {
        /* v1.75 山③：火狐地基 syscall 验收——robust futex
           （EOWNERDEAD）/inotify 三件套/memfd 共享映射，
           全过打 ff done、退出码 42。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGFF_LBA);
        if (!entry) { printf("linuxff: bad or unsupported ELF\n"); return; }
        printf("loading glibc firefox-foundation test...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "linuxwg")) {
        /* v1.75 山④：widget 地基验收——fbdev 表面+窗口+8x8 文字
           +键盘鼠标事件循环，ESC 退出 code 42。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGWG_LBA);
        if (!entry) { printf("linuxwg: bad or unsupported ELF\n"); return; }
        printf("loading glibc widget demo...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "fbtest")) {
        /* v1.76 山⑤：/dev/fb0 帧缓冲设备验收——open/ioctl 两问
           /mmap 显存/画渐变+白框+红条/读回采样点，全过 exit 42。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGFB_LBA);
        if (!entry) { printf("fbtest: bad or unsupported ELF\n"); return; }
        printf("loading glibc fbdev test...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
    } else if (str_eq(line, "ffxtest")) {
        /* v1.79：disk3 火狐文件仓验收——glibc 文件 API 打 /ffx/ 路径，
           stat/read/pread/全扫校验/ELF 魔数/unlink 拒绝，全过 ALL DONE。 */
        if (!compat_uid_ok()) return;
        u64 entry = elf_load_disk(LINUX_PROGFFX_LBA);
        if (!entry) { printf("ffxtest: bad or unsupported ELF\n"); return; }
        printf("loading glibc ffstore test...\n");
        linux_exec(entry, elf_brk_end, elf_phdr_va, elf_phnum);
        return;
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
        /* v1.58：用户明确要求拼音输入法不加门禁，保持人人能用 */
        py_on = !py_on;
        py_len = 0; py_cand = 0; py_hits = 0; py_w = 3;   /* 切换时清掉半截拼音 */
        if (py_on)
            printf("%s", L("pinyin ON: type letters, SPACE shows candidates, digit picks one; 'py' turns it off\n",
                           "拼音输入开：打字母，空格出候选，数字选字；再输 py 关掉\n"));
        else
            printf("%s", L("pinyin OFF\n", "拼音输入关\n"));
    } else if (str_eq(line, "whoami")) {
        if (cur_uid == 0)
            printf("%s", L("root (uid 0, administrator)\n", "root（uid 0，管理员）\n"));
        else if (cur_uid == 1000)
            printf("%s", L("system (uid 1000, core services)\n", "system（uid 1000，系统核心服务）\n"));
        else if (cur_uid == 2000)
            printf("%s", L("debug (uid 2000, no password)\n", "debug（uid 2000，调试）\n"));
        else
            printf("%s", L("user (plain user; su to become root)\n",
                            "user（普通用户；输 su 变 root）\n"));
    } else if (str_eq(line, "su")) {
        /* v1.52 多用户：带号切身份——su 1000 = 系统服务管理员
         * （密码 XHG，投屏这类核心服务用），su 2000 = 调试（免密）；
         * 不带号还是老规矩切 root。root 切谁都不用密码。 */
        if (arg && arg[0]) {
            int target = atoi_simple(arg);
            if (target != 1000 && target != 2000) {
                printf("%s", L("su: unknown uid (try 1000 or 2000)\n",
                                "没有这个号：只有 1000 和 2000\n"));
                return;
            }
            if (cur_uid == target) {
                printf("%s", L("su: already that uid\n", "已经是这个身份了\n"));
                return;
            }
            if (cur_uid != 0 && target == 1000) {
                printf("%s", L("password: ", "密码："));
                char pw[32];
                read_password(pw, 32);
                u8 d[32];
                pw_hash(pw, pwrec.salt, pwrec.iter, d);
                for (int i = 0; i < 32; i++)
                    if (d[i] != uid1000_hash[i]) {
                        printf("%s", L("su: wrong password\n", "密码错了\n"));
                        return;
                    }
            }
            cur_uid = target;
            printf(L("now uid %d (exit to drop back)\n",
                     "现在是 uid %d 了（exit 退回普通用户）\n"), target);
            return;
        }
        /* 无参：老 su → root */
        if (cur_uid == 0) { printf("%s", L("su: you are already root\n", "你已经是 root 了\n")); return; }
        printf("%s", L("password: ", "密码："));
        char pw[32];
        read_password(pw, 32);
        if (pw_check(pw)) {
            cur_uid = 0;
            printf("%s", L("now you are root (exit to drop back)\n",
                           "对了，现在是 root 了（exit 退回普通用户）\n"));
        } else {
            printf("%s", L("su: wrong password\n", "密码错了\n"));
        }
    } else if (str_eq(line, "exit")) {
        if (cur_uid >= 0) {
            cur_uid = -1;
            printf("%s", L("dropped back to plain user\n", "退回普通用户了\n"));
        } else {
            printf("%s", L("exit: you are not root\n", "你本来就不是 root\n"));
        }
    } else if (str_eq(line, "passwd")) {
        /* v1.8：root 改密码，只存 SHA-256 摘要，重启恢复默认 minios */
        if (!user_is_root()) { printf("%s", L("passwd: permission denied (su first)\n",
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
        if (!user_is_root()) { printf("%s", L("pwinfo: permission denied (su first)\n",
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
    } else if (str_eq(line, "alias")) {
        /* v1.65：alias 列表；alias 名字=命令串 设置（值可带参数，含空格） */
        if (!arg || !arg[0]) {
            if (!alias_count) {
                printf("%s", L("alias: none yet. usage: alias name=command\n",
                               "还没有别名。用法：alias 名字=命令串\n"));
                return;
            }
            for (int i = 0; i < alias_count; i++)
                printf("%s=%s\n", alias_name[i], alias_val[i]);
            return;
        }
        char *eq = arg;
        while (*eq && *eq != '=') eq++;
        if (*eq != '=') { printf("usage: alias name=command\n"); return; }
        *eq = 0;
        char *val = eq + 1;
        if (!arg[0] || !val[0]) { printf("usage: alias name=command\n"); return; }
        if (str_len8(arg) >= ALIAS_NAME) { printf("alias: name too long (15 max)\n"); return; }
        if (str_len8(val) >= ALIAS_VAL) { printf("alias: value too long (95 max)\n"); return; }
        int found = -1;
        for (int i = 0; i < alias_count; i++)
            if (str_eq(alias_name[i], arg)) { found = i; break; }
        if (found < 0) {
            if (alias_count >= ALIAS_MAX) { printf("alias: table full (8 max)\n"); return; }
            found = alias_count;
            alias_count++;
            int i = 0;
            while (arg[i]) { alias_name[found][i] = arg[i]; i++; }
            alias_name[found][i] = 0;
        }
        int i = 0;
        while (val[i]) { alias_val[found][i] = val[i]; i++; }
        alias_val[found][i] = 0;
        printf("alias: %s=%s\n", alias_name[found], alias_val[found]);
    } else if (str_eq(line, "edit")) {
        /* v1.66：文本编辑器。edit /path/file 打开（没有就新建）。 */
        edit_run(arg);
    } else if (str_eq(line, "beep")) {
        /* v1.65：PC 喇叭。beep [频率Hz] [毫秒]，默认 880Hz 200ms。 */
        u32 freq = 880, ms = 200;
        if (arg && arg[0]) {
            freq = (u32)atoi_simple(arg);
            char *a2 = split_arg(arg);
            if (a2 && a2[0]) ms = (u32)atoi_simple(a2);
        }
        speaker_play(freq, ms);
        printf("beep: %d Hz, %d ms\n", freq, ms);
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
        speaker_play(440, 120);   /* v1.65：敲错命令「哔」一声（用户点单） */
    }
}

/* v1.65：一行可能带管道、重定向和别名。执行顺序：
 *   1. 别名展开（第一个词换成别名值，只展开一层）；
 *   2. 输出重定向 > 覆盖 / >> 追加（有 > 就不管 |，够用）；
 *   3. 输入重定向 < 文件内容当输入喂给命令；
 *   4. 都没有就走老管道：左边输出接住喂给右边。
 * 重定向目标以 / 开头走磁盘文件系统（重启还在），否则走内存盘。 */
static void exec_line(char *line) {
    /* ---- 别名展开 ---- */
    static char exp[300];
    {
        int n = 0;
        while (line[n] && line[n] != ' ') n++;
        if (n > 0 && n < ALIAS_NAME) {
            char first[ALIAS_NAME];
            for (int i = 0; i < n; i++) first[i] = line[i];
            first[n] = 0;
            const char *aval = 0;
            if (alias_lookup(first, &aval)) {
                int j = 0;
                while (aval[j] && j < (int)sizeof(exp) - 1) { exp[j] = aval[j]; j++; }
                for (int i = n; line[i] && j < (int)sizeof(exp) - 1; i++) { exp[j] = line[i]; j++; }
                exp[j] = 0;
                line = exp;
            }
        }
    }

    /* ---- 找重定向记号 ---- */
    char *gt = 0, *lt = 0;
    int gt_append = 0;
    for (char *p = line; *p; p++) {
        if (p[0] == '>' && !gt && !lt) { gt = p; gt_append = (p[1] == '>'); }
        else if (p[0] == '<' && !gt && !lt) lt = p;
    }

    /* ---- 输出重定向：跑左边，输出接住写文件 ---- */
    if (gt) {
        *gt = 0;
        char *file = gt + (gt_append ? 2 : 1);
        while (*file == ' ') file++;
        if (!file[0]) { printf("redirect: need file after >\n"); return; }
        int e = str_len8(line);
        while (e > 0 && line[e - 1] == ' ') line[--e] = 0;
        if (!line[0]) { printf("redirect: need command before >\n"); return; }
        if (file[0] == '/' && !disk_write_ok()) {   /* v1.65：写盘跟 mwrite 同一身份闸 */
            printf("%s", L("redirect: permission denied (need root or uid 1000)\n",
                           "没有权限：写盘重定向要 root 或 uid 1000\n"));
            return;
        }
        static char rout[8192];
        console_capture(rout, (int)sizeof(rout) - 1);
        run_cmd(line);
        console_capture(0, 0);
        int n = console_captured_len();
        rout[n] = 0;
        if (file[0] == '/') {                       /* 磁盘文件系统 */
            if (gt_append) {
                static char old[8192];
                int on = mfs_read_file(file, old, sizeof(old) - 1);
                if (on < 0) on = 0;
                if (on + n > (int)sizeof(old) - 1) { printf("redirect: too big to append\n"); return; }
                for (int i = 0; i < n; i++) old[on + i] = rout[i];
                old[on + n] = 0;
                int r = mfs_write_file(file, old, (u32)(on + n));
                if (r == 0) printf("redirect: appended %d B -> %s\n", on + n, file);
                else printf("redirect: write failed (%d)\n", r);
            } else {
                int r = mfs_write_file(file, rout, (u32)n);
                if (r == 0) printf("redirect: saved %d B -> %s\n", n, file);
                else printf("redirect: write failed (%d)\n", r);
            }
        } else {                                    /* 内存盘 */
            static char mout[8192];
            int on = 0;
            if (gt_append) {
                const char *oldm = fs_read(file);
                if (oldm) while (oldm[on]) { mout[on] = oldm[on]; on++; }
            }
            if (on + n > (int)sizeof(mout) - 1) n = (int)sizeof(mout) - 1 - on;
            for (int i = 0; i < n; i++) mout[on + i] = rout[i];
            mout[on + n] = 0;
            int r = fs_write(file, mout);
            if (r == 0) printf("redirect: saved %d B -> %s\n", on + n, file);
            else printf("redirect: memory-disk write failed (%d)\n", r);
        }
        return;
    }

    /* ---- 输入重定向：文件内容接进管道口，命令照常读 ---- */
    if (lt) {
        *lt = 0;
        char *file = lt + 1;
        while (*file == ' ') file++;
        if (!file[0]) { printf("redirect: need file after <\n"); return; }
        int e = str_len8(line);
        while (e > 0 && line[e - 1] == ' ') line[--e] = 0;
        if (!line[0]) { printf("redirect: need command before <\n"); return; }
        if (file[0] == '/') {
            int n = mfs_read_file(file, pipe_buf, sizeof(pipe_buf) - 1);
            if (n < 0) { printf("redirect: no such file: %s\n", file); return; }
            pipe_buf[n] = 0;
        } else {
            const char *oldm = fs_read(file);
            if (!oldm) { printf("redirect: no such file: %s\n", file); return; }
            int n = 0;
            while (oldm[n] && n < (int)sizeof(pipe_buf) - 1) { pipe_buf[n] = oldm[n]; n++; }
            pipe_buf[n] = 0;
        }
        pipe_in = pipe_buf;
        run_cmd(line);
        pipe_in = 0;
        return;
    }

    /* ---- 老管道 ---- */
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

/* v1.59：AI 自己敲终端——目标进来自主循环：问 GLM 要一条命令，
 * 执行、看输出、接着要，直到它说 DONE 或步数用完。
 * 安全带：危险命令直接拒（mformat/wpoke/rm 开头），执行走普通
 * 用户权限（开机自动 uid 1000，写盘类命令本来就要 root）。 */
static void ai_agent_run(const char *goal) {
    static char reply[1024], out[1024], last[384], prompt[470], cmd[220];
    last[0] = 0;
    printf("%s", L("aiagent: AI takes the terminal (max 6 steps)\n",
                   "aiagent：AI 接管终端（最多 6 步，干完自动停）\n"));
    for (int step = 1; step <= 6; step++) {
        /* 拼 prompt：目标 + 最近输出（换行压成空格） */
        int n = 0;
        const char *tpl1 = L("You operate a mini Linux terminal. Goal: ",
                             "你在操作一个迷你 Linux 终端。目标：");
        const char *tpl2 = L(". Recent output: ", "。最近输出：");
        const char *tpl3 = L(". Reply with ONE command only, no explanation; "
                             "reply DONE if the goal is done",
                             "。只回复一条要执行的命令，不要解释；目标已完成就只回复 DONE");
        const char *s;
        for (s = tpl1; *s && n < (int)sizeof(prompt) - 1; s++) prompt[n++] = *s;
        for (s = goal; *s && n < (int)sizeof(prompt) - 1; s++) prompt[n++] = *s;
        for (s = tpl2; *s && n < (int)sizeof(prompt) - 1; s++) prompt[n++] = *s;
        for (s = last; *s && n < (int)sizeof(prompt) - 1; s++) prompt[n++] = *s;
        for (s = tpl3; *s && n < (int)sizeof(prompt) - 1; s++) prompt[n++] = *s;
        prompt[n] = 0;
        for (char *p = prompt; *p; p++) if (*p == '\n' || *p == '\r') *p = ' ';

        console_capture(reply, (int)sizeof(reply) - 1);
        run_ai_app(prompt);
        console_capture(0, 0);

        /* 解析：第一条非空行就是命令 */
        char *cmdp = 0;
        for (char *p = reply; *p; p++) {
            if (*p == '\n' || *p == '\r') { *p = 0; continue; }
            if (!cmdp) cmdp = p;
            break;                       /* 第一段非空开头 */
        }
        /* 找到行尾截断 */
        if (cmdp) {
            for (char *p = cmdp; *p; p++)
                if (*p == '\n' || *p == '\r') { *p = 0; break; }
        }
        if (!cmdp || !cmdp[0] || has_sub(reply, "AI-ERR")) {
            printf("aiagent: no command from AI, stop\n");
            return;
        }
        /* 去引号、限长 */
        while (*cmdp == '"' || *cmdp == ' ') cmdp++;
        int cl = 0;
        while (cmdp[cl] && cmdp[cl] != '"' && cl < (int)sizeof(cmd) - 1) {
            cmd[cl] = cmdp[cl]; cl++;
        }
        cmd[cl] = 0;
        for (char *p = cmd; *p; p++) if (*p == '\n' || *p == '\r') *p = ' ';
        if (str_eq(cmd, "DONE") || str_eq(cmd, "done")) {
            printf("aiagent: DONE (%d step%s)\n", step, step > 1 ? "s" : "");
            return;
        }
        /* 安全带 */
        if (has_sub(cmd, "mformat") || has_sub(cmd, "wpoke") ||
            (cmd[0] == 'r' && cmd[1] == 'm' && (cmd[2] == ' ' || cmd[2] == 0))) {
            printf("aiagent: refused dangerous command: %s\n", cmd);
            return;
        }
        printf("[ai] $ %s\n", cmd);
        console_capture(out, (int)sizeof(out) - 1);
        exec_line(cmd);
        console_capture(0, 0);
        printf("%s", out);               /* 执行过程给用户看 */
        /* 尾部 383 字节进下一轮 prompt */
        int olen = 0;
        while (out[olen]) olen++;
        const char *tail = olen > (int)sizeof(last) - 1 ? out + olen - (int)sizeof(last) + 1 : out;
        int j = 0;
        for (const char *p = tail; *p; p++) last[j++] = (*p == '\n') ? ' ' : *p;
        last[j] = 0;
    }
    printf("aiagent: step limit, stop\n");
}

/* ---- v1.1 Tab 补全：按已知命令表补第一个词 ---- */
static const char *cmd_tab[] = {
    "help", "clear", "echo", "uptime", "ticks", "kaslr", "smp", "shstk", "tasks", "mem",
    "alloc", "free", "send", "recv", "ls", "write", "read", "del",
    "run", "save", "load", "spawn", "kill", "prio", "wpoke",
    "script", "art", "art1", "corrupt",
    "count", "grep", "ls2", "put2", "get2", "run3", "linux", "linux2",
    "linux3", "linux4", "linux5", "linux6", "linux7", "linux8",
    "linux10", "busybox", "linux9",
    "net", "dhcp", "ping", "ping6", "dns", "ip", "nat", "say", "name", "web", "serve", "desktop", "e1000",
    "wget", "install", "export", "env", "linux11", "linux12",
    "lang", "py", "whoami", "su", "exit", "passwd", "pwinfo", "post",
    "xhgsum", "tls13", "tls13h", "https", "wxtest", "ai", "cloud",
    "aiagent", "wall", "alias", "beep", "edit", "linuxpt", "linuxep",
    "linuxserv", "linuxpoll", "linuxevt", "linuxtfd", "linuxsch", "linux17", "bench", "gdemo", "memtest", "linuxff", "linuxwg", "fbtest", "ffx", "ffxtest", 0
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

/* v1.53：开机自动领 IP——后台任务跑一次 dhcp，不挡开机不挡打字。
 * 有服务器秒领；没服务器 10 秒后安静认输（提示手动 dhcp 重试） */
static void task_dhcpboot(void) {
    while (sys_ticks < 100) asm volatile("hlt");   /* 先睡 1 秒让链路稳一稳 */
    int r = net_dhcp();
    sched_hold(1);
    hb_print_begin();
    if (r == 0)
        printf("%s", L("[net] auto dhcp: address ready\n",
                       "[net] 开机自动领址：IP 到手，直接能用\n"));
    else
        printf("%s", L("[net] auto dhcp: no server (run 'dhcp' to retry)\n",
                       "[net] 开机自动领址：没等到服务器（可手动 dhcp 重试）\n"));
    hb_print_end();
    sched_hold(0);
    sched_mark_dead();
    for (;;) { asm volatile("sti"); asm volatile("hlt"); }
}

/* v1.56：核心服务开机自启表——开机逐条以 uid 1000 执行。
 * 只放非阻塞服务；serve/cast 这类要占着终端的不进表 */
static const char *boot_services[] = {
    "local load",
    0
};
static void boot_autostart(void) {
    int save = cur_uid;
    cur_uid = 1000;                       /* 核心服务统一挂系统服务身份 */
    for (int i = 0; boot_services[i]; i++) {
        char bcmd[64];                    /* 字面量在只读段，拷出来再跑 */
        int k = 0;
        while (boot_services[i][k] && k < 63) { bcmd[k] = boot_services[i][k]; k++; }
        bcmd[k] = 0;
        printf("%s", L("[boot] ", "[开机服务] "));
        printf("%s", bcmd);
        printf("%s", "\n");
        run_cmd(bcmd);
    }
    cur_uid = save;                       /* 回到普通用户，规矩不变 */
}

/* ---- v1.67：桌面终端窗口用——跑一条命令，输出接进缓冲不画屏。
 * 交互式命令（要独占键盘或整屏的）在窗口里跑会卡死，直接婉拒。 */
void shell_run_capture(const char *cmd, char *out, int outmax) {
    static const char *blocked[] = { "edit", "py", "desktop", "su", "passwd", 0 };
    char first[24];
    int i = 0;
    while (cmd[i] && cmd[i] != ' ' && i < 23) { first[i] = cmd[i]; i++; }
    first[i] = 0;
    for (int b = 0; blocked[b]; b++) {
        if (str_eq(first, blocked[b])) {
            console_capture(out, outmax - 1);
            printf("「%s」要在全屏终端里跑，窗口里先不接\n", first);
            console_capture(0, 0);
            out[console_captured_len()] = 0;
            return;
        }
    }
    char tmp[128];
    for (i = 0; cmd[i] && i < 127; i++) tmp[i] = cmd[i];
    tmp[i] = 0;
    console_capture(out, outmax - 1);
    run_cmd(tmp);
    console_capture(0, 0);
    out[console_captured_len()] = 0;
}

void task_shell(void) {
    int len = 0;
    pw_load();               /* v1.24：开机读密码记录，盘上没有就造默认的 */
    pw_hash("XHG", pwrec.salt, pwrec.iter, uid1000_hash);  /* v1.52：uid 1000 口令摘要 */
    boot_autostart();        /* v1.56：核心服务开机自动挂 uid 1000 跑起来 */
    sched_spawn(task_dhcpboot);  /* v1.53：开机自动领 IP（后台，不挡打字） */
    boot_melody();           /* v1.65：开机自作曲（中断已开，安全发声） */
    /* v1.57：开机自动进图形桌面（默认中文界面），点终端图标或按
       任意键退出桌面，落回命令行——桌面退出路径自带 console_clear */
    console_cn(1);
    g_lang = 1;
    desktop_run();
    /* v1.58：开机自动进入 uid 1000（核心服务身份），免手动 su——
     * links/ai/py/兼容层/cast/cloud 开箱即用；exit 仍退回普通用户，
     * 门禁照常生效（退出后想回来就 su 1000） */
    cur_uid = 1000;
    printf("%s", L("[auth] auto login: uid 1000 (core services; exit to step down)\n",
                   "[身份] 开机自动进入 uid 1000（核心服务；exit 退回普通用户）\n"));
    at_prompt = 1;
    print_prompt();
    /* v1.67：退桌面的那个键别吞——可打印字符直接落进命令行当第一个字，
     * 开机按一个键就能接着打命令，不用重敲 */
    {
        extern int desktop_exit_key;
        int k = desktop_exit_key;
        desktop_exit_key = -1;
        if (k >= 32 && k < 127) {
            shell_line[0] = (char)k;
            shell_line[1] = 0;
            shell_len = 1;
            len = 1;                      /* 行长度计数同步，别把种子顶掉 */
            console_putc((char)k);
        }
    }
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
                        if (len < 255) {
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
        } else if (c == 27) {
            /* v1.35.1：键盘修好后 ESC 能送到了。单按 ESC 不进命令行，
             * 它是 serve 打烊键，留在行里只会捣乱 */
        } else if (len < 255) {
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
            if (hb_print_begin()) {
                printf("[b] heartbeat, uptime %d s\n", sys_ticks / 100);
                hb_print_end();
            }
            /* 念收到的信，并每封回一个 ack */
            while (mbox_recv(BOX_HB, m) == 0) {
                if (hb_print_begin()) {
                    printf("[b] got: %s\n", m);
                    hb_print_end();
                }
                mbox_send(BOX_SH, "ack");
            }
            sched_hold(0);
        } else {
            asm volatile("hlt");   /* 没到点就睡，等下一个计时器中断 */
        }
    }
}
