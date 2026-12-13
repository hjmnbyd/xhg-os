/* ============================================================
 * XHG OS v1.64 — 救援内核（64 位独立小系统）
 * 主内核进不去时的第二道门：报原因、救砖、修复、备份、恢复。
 * 不依赖主内核任何代码：自己点 VGA 文字屏、自己驱动 ATA 盘。
 *
 * 信箱（stage2 留的便签，物理=虚拟，恒等映射）：
 *   0x5818 启动盘号(0x80 主/0x81 从)   0x581C 期望校验和
 *   0x5820 实得校验和                  0x5824 连续失败次数
 *   0x582C 主内核文件字节数
 * 账本扇区 LBA 450（v1.73 挪位）：+0 magic +4 fail_count +8/+12 期望/实得 +16 原因码
 * ============================================================ */

typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned int   u32;
typedef unsigned long  u64;

/* ---------- VGA 文字屏（80x25，救援模式不切高分屏） ---------- */
static volatile u16 *const VGA = (volatile u16 *)0xB8000UL;
static int cx, cy;

static void rputc(char c) {
    if (c == '\n') { cx = 0; cy++; }
    else if (c == '\r') { cx = 0; }
    else {
        VGA[cy * 80 + cx] = 0x0A00 | (u8)c;
        cx++;
    }
    if (cx >= 80) { cx = 0; cy++; }
    if (cy >= 25) { cy = 24; }          /* 简化：满了盖底行 */
}

static void rputs(const char *s) {
    while (*s) rputc(*s++);
}

static void rputhex(u32 v) {
    static const char d[] = "0123456789ABCDEF";
    for (int i = 28; i >= 0; i -= 4) rputc(d[(v >> i) & 0xF]);
}

static void rputdec(u32 v) {
    char b[12]; int i = 11;
    b[i] = 0;
    do { b[--i] = '0' + v % 10; v /= 10; } while (v);
    rputs(&b[i]);
}

/* ---------- 端口 IO ---------- */
static inline void outb(u16 p, u8 v)  { asm volatile("outb %0,%1" : : "a"(v), "Nd"(p)); }
static inline void outl(u16 p, u32 v) { asm volatile("outl %0,%1" : : "a"(v), "Nd"(p)); }
static inline u8  inb(u16 p)          { u8 v; asm volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline void io_delay(void)     { outb(0x80, 0); }

/* ---------- 信箱 ---------- */
#define MB_BOOTDRV   (*(volatile u8  *)0x5818UL)
#define MB_EXP       (*(volatile u32 *)0x581CUL)
#define MB_ACT       (*(volatile u32 *)0x5820UL)
#define MB_FAILCNT   (*(volatile u32 *)0x5824UL)
#define MB_KBYTES    (*(volatile u32 *)0x582CUL)

/* ---------- 账本 ---------- */
#define STAT_MAGIC   0x58475358u
#define STAT_LBA     450u   /* v1.73：账本让位内核镜像，从 398 挪来 */
#define STAT_EXP     8u
#define STAT_ACT     12u
#define STAT_REASON  16u

/* ---------- 布局常量 ---------- */
#define SYS_LBA      1u       /* 系统区：引导+stage2+内核+封印+账本 */
#define SYS_N        400u
#define DATA_LBA     8192u    /* MFS 数据区 */
#define DATA_N       8203u
#define BK_SYS       0u       /* 备盘上的落点 */
#define BK_DATA      2000u
#define RESCUE_LBA   100000u

/* ---------- ATA PIO（主通道，LBA28，一次一扇） ---------- */
#define ATA_DATA    0x1F0
#define ATA_SECC    0x1F2
#define ATA_LBA0    0x1F3
#define ATA_LBA1    0x1F4
#define ATA_LBA2    0x1F5
#define ATA_DRIVE   0x1F6
#define ATA_CMD     0x1F7
#define ATA_STATUS  0x1F7
#define ATA_CTRL    0x3F6

static int mdrive = 0;      /* 主盘：0=master 1=slave */
static int bdrive  = -1;    /* 备盘：另一块；-1=没有 */

static int ata_wait_bsy(void) {
    for (int i = 0; i < 2000000; i++) {
        u8 s = inb(ATA_STATUS);
        if (!(s & 0x80)) return (s & 0x01) ? -1 : 0;   /* BSY 清了；ERR 报错 */
    }
    return -1;
}

static int ata_wait_drq(void) {
    for (int i = 0; i < 2000000; i++) {
        u8 s = inb(ATA_STATUS);
        if (s & 0x01) return -1;                       /* ERR */
        if (!(s & 0x80) && (s & 0x08)) return 0;       /* 不忙且 DRQ */
    }
    return -1;
}

/* 读写一个扇区。write=0 读 / 1 写。0 成功，-1 失败。 */
static int ata_rw(int drive, u32 lba, int write, u8 *buf) {
    outb(ATA_DRIVE, 0xE0 | ((drive & 1) << 4) | ((lba >> 24) & 0x0F));
    io_delay(); io_delay(); io_delay(); io_delay();
    outb(ATA_SECC, 1);
    outb(ATA_LBA0, lba & 0xFF);
    outb(ATA_LBA1, (lba >> 8) & 0xFF);
    outb(ATA_LBA2, (lba >> 16) & 0xFF);
    outb(ATA_CMD, write ? 0x30 : 0x20);
    if (ata_wait_drq()) return -1;
    if (write) {
        const u16 *w = (const u16 *)buf;
        for (int i = 0; i < 256; i++) {
            asm volatile("outw %0,%1" : : "a"(w[i]), "Nd"(ATA_DATA));
        }
        outb(ATA_CMD, 0xE7);           /* flush cache */
        if (ata_wait_bsy()) return -1;
    } else {
        u16 *w = (u16 *)buf;
        for (int i = 0; i < 256; i++) {
            asm volatile("inw %1,%0" : "=a"(w[i]) : "Nd"(ATA_DATA));
        }
    }
    return (inb(ATA_STATUS) & 0x01) ? -1 : 0;
}

/* ---------- 键盘（轮询 PS/2，扫描码集 1） ---------- */
static int kbd_getkey(void) {          /* 返回 ASCII；无键返回 0 */
    if (!(inb(0x64) & 1)) return 0;
    u8 sc = inb(0x60);
    if (sc & 0x80) return 0;           /* 松开 */
    /* 第一套扫描码 → ASCII。用指定初始化按扫描码写，不再数格子
       （第一版把 z~m 整段错位 3 格、回车 0x1C 映射成 0，实测
       救援台打字全乱且回车无反应） */
    static const char map[128] = {
        [0x02]='1',[0x03]='2',[0x04]='3',[0x05]='4',[0x06]='5',
        [0x07]='6',[0x08]='7',[0x09]='8',[0x0A]='9',[0x0B]='0',
        [0x0C]='-',[0x0D]='=',[0x0E]='\b',[0x0F]='\t',
        [0x10]='q',[0x11]='w',[0x12]='e',[0x13]='r',[0x14]='t',
        [0x15]='y',[0x16]='u',[0x17]='i',[0x18]='o',[0x19]='p',
        [0x1A]='[',[0x1B]=']',[0x1C]='\n',
        [0x1E]='a',[0x1F]='s',[0x20]='d',[0x21]='f',[0x22]='g',
        [0x23]='h',[0x24]='j',[0x25]='k',[0x26]='l',
        [0x27]=';',[0x28]='\'',[0x29]='`',[0x2B]='\\',
        [0x2C]='z',[0x2D]='x',[0x2E]='c',[0x2F]='v',[0x30]='b',
        [0x31]='n',[0x32]='m',
        [0x33]=',',[0x34]='.',[0x35]='/',[0x39]=' ',
    };
    return (sc < 128) ? map[sc] : 0;
}

static void readline(char *buf, int max) {
    int n = 0;
    for (;;) {
        int c = kbd_getkey();
        if (!c) continue;
        if (c == '\n') { rputc('\n'); buf[n] = 0; return; }
        if (c == '\b') {
            if (n > 0) { n--; rputc('\b'); rputc(' '); rputc('\b'); }
            continue;
        }
        if (c >= 0x20 && n < max - 1) { buf[n++] = (char)c; rputc((char)c); }
    }
}

static int streq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

/* ---------- 账本读写 ---------- */
static u8 sbuf[512];

static int stat_load(void)  { return ata_rw(mdrive, STAT_LBA, 0, sbuf); }
static int stat_save(void)  { return ata_rw(mdrive, STAT_LBA, 1, sbuf); }

static u32 stat_failcnt(void) {
    if (stat_load()) return 0;
    if (*(u32 *)(sbuf + 0) != STAT_MAGIC) return 0;
    return *(u32 *)(sbuf + 4);
}

/* ---------- 拷贝扇区（带进度点） ---------- */
static int copy_sectors(int sdrv, u32 slba, int ddrv, u32 dlba, u32 n, const char *label) {
    rputs(label);
    rputs(" ...");
    for (u32 i = 0; i < n; i++) {
        if (ata_rw(sdrv, slba + i, 0, sbuf)) { rputs(" READ FAIL\n"); return -1; }
        if (ata_rw(ddrv, dlba + i, 1, sbuf)) { rputs(" WRITE FAIL\n"); return -1; }
        if ((i & 127) == 127) rputc('.');
    }
    rputs(" ok\n");
    return 0;
}

/* ---------- 命令 ---------- */
static void cmd_info(void) {
    rputs("--- XHG OS rescue info ---\n");
    rputs("boot drive: 0x"); rputhex(MB_BOOTDRV); rputs("\n");
    rputs("fail count: "); rputdec(MB_FAILCNT); rputs("\n");
    rputs("kernel sum: expect="); rputhex(MB_EXP);
    rputs("  got="); rputhex(MB_ACT); rputs("\n");
    /* 现场重算一遍主内核校验和，报镜像是否完好 */
    u32 sum = 0;
    u32 n = MB_KBYTES;
    const volatile u8 *p = (const volatile u8 *)0x9000UL;
    for (u32 i = 0; i < n; i++) sum += p[i];
    rputs("live recheck: ");
    if (sum == MB_EXP) rputs("KERNEL IMAGE OK\n");
    else { rputs("IMAGE BROKEN (live sum="); rputhex(sum); rputs(")\n"); }
    /* 备盘在不在：读它 0 号扇区看引导签名 */
    if (bdrive < 0) { rputs("backup disk: NONE\n"); return; }
    if (ata_rw(bdrive, 0, 0, sbuf) == 0 && sbuf[510] == 0x55 && sbuf[511] == 0xAA)
        rputs("backup disk: present (has bootable backup)\n");
    else
        rputs("backup disk: present but no backup yet (run 'bk' first)\n");
}

static void cmd_bk(void) {
    if (bdrive < 0) { rputs("no backup disk!\n"); return; }
    rputs("backup: system + data -> backup disk\n");
    if (copy_sectors(mdrive, SYS_LBA,  bdrive, BK_SYS,  SYS_N,  " system")) return;
    if (copy_sectors(mdrive, DATA_LBA, bdrive, BK_DATA, DATA_N, " data"))   return;
    rputs("backup done. keep this disk safe!\n");
}

static void cmd_fix(void) {   /* 救砖/修复：备盘系统区写回主盘 */
    if (bdrive < 0) { rputs("no backup disk!\n"); return; }
    rputs("restore SYSTEM (unbrick)? type y to confirm: ");
    char line[8];
    readline(line, 8);
    if (line[0] != 'y') { rputs("cancelled.\n"); return; }
    if (copy_sectors(bdrive, BK_SYS, mdrive, SYS_LBA, SYS_N, " system")) return;
    rputs("system restored. type 'boot' to try, or 'clear' then reboot.\n");
}

static void cmd_rsd(void) {   /* 恢复数据：备盘数据区写回主盘 */
    if (bdrive < 0) { rputs("no backup disk!\n"); return; }
    rputs("restore DATA (overwrites current files)? type y to confirm: ");
    char line[8];
    readline(line, 8);
    if (line[0] != 'y') { rputs("cancelled.\n"); return; }
    if (copy_sectors(bdrive, BK_DATA, mdrive, DATA_LBA, DATA_N, " data")) return;
    rputs("data restored.\n");
}

static void cmd_clear(void) {
    if (stat_load()) { rputs("status read fail\n"); return; }
    *(u32 *)(sbuf + 4) = 0;
    *(u32 *)(sbuf + STAT_REASON) = 0;
    if (stat_save()) { rputs("status write fail\n"); return; }
    rputs("fail counter cleared. next boot tries normal boot.\n");
}

static void cmd_boot(void) {
    /* v1.77 修复：旧版直接 jmp 0x4000000——救援路径（boot_rescue）
       回主路时跳过了 stage2 的「内核拷到物理 P + 挂 PD[32..34] 细
       页表」整段，v1.71 KASLR 后该虚拟地址只落到 PD[32] 恒等大页
       （物理 64MB），那里没有内核镜像，取指落空必卡死（实测：
       clear+boot 卡 "trying normal boot..."，冷启动正常）。
       改为：销账 + 硬复位，冷启动走 stage2 正常引导——体检过
       内核自己销账，体检不过自动回救援台，语义闭环。 */
    rputs("trying normal boot (reboot into fresh path)...\n");
    if (stat_load() == 0) {
        *(u32 *)(sbuf + 4) = 0;
        *(u32 *)(sbuf + STAT_REASON) = 0;
        stat_save();
    }
    for (volatile int i = 0; i < 1000000; i++) { }
    outb(0x64, 0xFE);
    for (;;) asm volatile("hlt");
}

static void cmd_rb(void) {
    rputs("rebooting...\n");
    for (volatile int i = 0; i < 100000; i++) { }
    outb(0x64, 0xFE);
    for (;;) asm volatile("hlt");
}

/* ---------- 主循环 ---------- */
void rescue_main(void) {
    cx = 0; cy = 0;
    for (int i = 0; i < 80 * 25; i++) VGA[i] = 0x0700;

    /* 盘号：主盘=启动盘；备盘=另一块。软盘启动（<0x80）没有 ATA 主盘 */
    if (MB_BOOTDRV == 0x81) { mdrive = 1; bdrive = 0; }
    else if (MB_BOOTDRV == 0x80) { mdrive = 0; bdrive = 1; }
    else { mdrive = 0; bdrive = -1; }

    rputs("=============================================\n");
    rputs("  XHG OS RESCUE / REPAIR (64-bit)  v1.64\n");
    rputs("=============================================\n");
    if (MB_FAILCNT) {
        rputs("last boot failed "); rputdec(MB_FAILCNT);
        rputs(" time(s). this is repair mode.\n");
    }
    rputs("commands:\n");
    rputs("  info  - why boot failed / disk status\n");
    rputs("  bk    - backup system+data to backup disk\n");
    rputs("  fix   - restore system (unbrick)\n");
    rputs("  rsd   - restore data files\n");
    rputs("  clear - clear fail counter\n");
    rputs("  boot  - try normal boot now\n");
    rputs("  rb    - reboot\n");

    static char line[32];
    for (;;) {
        rputs("rescue> ");
        readline(line, 32);
        if (streq(line, "info"))       cmd_info();
        else if (streq(line, "bk"))    cmd_bk();
        else if (streq(line, "fix"))   cmd_fix();
        else if (streq(line, "rsd"))   cmd_rsd();
        else if (streq(line, "clear")) cmd_clear();
        else if (streq(line, "boot"))  cmd_boot();
        else if (streq(line, "rb"))    cmd_rb();
        else if (line[0] == 0) { /* 空行 */ }
        else rputs("unknown command. try: info bk fix rsd clear boot rb\n");
    }
}
