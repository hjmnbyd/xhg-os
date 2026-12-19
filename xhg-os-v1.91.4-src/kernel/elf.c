/* ============================================================
 * MiniOS v1.1 — ELF64 程序装载器
 * 以前 run 加载的是裸二进制（链接时定死地址，整块拷进去就跳）。
 * 现在换成标准 ELF 格式：解析文件头 + 程序头，把 PT_LOAD 段
 * 搬到它们自己的虚拟地址，bss 部分清零，最后跳到 e_entry。
 * Linux 的可执行文件就是这个格式——离「能跑真程序」近了一步。
 * ============================================================ */
#include "kernel.h"

#define USER_BASE 0x200000UL    /* 用户程序区起点 */
#define USER_TOP  0x3600000UL   /* v1.71：用户区整块 52MB（0x200000~0x3600000） */

u64 elf_brk_end;     /* 装载后记录：bss 结尾（brk 起点） */
u64 elf_phdr_va;     /* 装载后记录：程序头表地址（auxv 用） */
u32 elf_phnum;       /* 装载后记录：程序头个数 */

/* ---- v1.20：动态链接 ----
 * 动态 ELF 的程序头里有一条 PT_INTERP（类型 3），内容是个字符串：
 * 「/lib64/ld-linux-x86-64.so.2」——意思是「我自己的重定位和库
 * 依赖，请交给这位中间人办」。装载器只负责把它记下来，真正的
 * 链接工作由 ld.so 自己完成（它自带重定位逻辑，见 linux6 命令）。 */
char elf_interp_path[128];
int  elf_has_interp;

struct elf_ehdr {
    u8  ident[16];              /* 前 4 字节 = 0x7F 'E' 'L' 'F'，第 5 字节 = 2 (64位) */
    u16 type;
    u16 machine;                /* 0x3E = x86-64 */
    u32 version;
    u64 entry;                  /* 程序入口 */
    u64 phoff;                  /* 程序头表在文件里的偏移 */
    u64 shoff;
    u32 flags;
    u16 ehsize;
    u16 phentsize;              /* 每个程序头的大小 */
    u16 phnum;                  /* 程序头个数 */
    u16 shentsize;
    u16 shnum;
    u16 shstrndx;
} __attribute__((packed));

struct elf_phdr {
    u32 type;                   /* 1 = PT_LOAD（要装进内存的段） */
    u32 flags;
    u64 offset;                 /* 段在文件里的偏移 */
    u64 vaddr;                  /* 段要放的虚拟地址 */
    u64 paddr;
    u64 filesz;                 /* 文件里有多少字节 */
    u64 memsz;                  /* 内存里占多少（bss = memsz - filesz） */
    u64 align;
} __attribute__((packed));

/* 从读进内存的 ELF 镜像装载所有 PT_LOAD 段，返回入口地址；0 = 失败 */
u64 elf_load(const u8 *img) {
    const struct elf_ehdr *eh = (const struct elf_ehdr *)img;
    if (eh->ident[0] != 0x7F || eh->ident[1] != 'E' ||
        eh->ident[2] != 'L'  || eh->ident[3] != 'F') return 0;
    if (eh->ident[4] != 2) return 0;             /* 只认 64 位 */
    if (eh->machine != 0x3E) return 0;           /* 只认 x86-64 */

    const u8 *p = img + eh->phoff;
    u64 max_end = 0;
    vm_user_reset();                 /* v1.34：先全部解锁，装载器才写得进 */
    for (int i = 0; i < eh->phnum; i++) {
        const struct elf_phdr *ph = (const struct elf_phdr *)p;
        p += eh->phentsize;
        if (ph->type != 1) continue;             /* PT_LOAD 才装 */
        if (ph->vaddr < USER_BASE || ph->vaddr + ph->memsz > USER_TOP)
            return 0;                            /* 越出用户区，拒绝 */
        u8 *v = (u8 *)ph->vaddr;
        for (u64 k = 0; k < ph->filesz; k++)     /* 文件部分照搬 */
            v[k] = img[ph->offset + k];
        for (u64 k = ph->filesz; k < ph->memsz; k++)
            v[k] = 0;                            /* bss 清零 */
        /* v1.34：按段属性上 W^X 锁（PF_X=1 执行，PF_W=2 写） */
        vm_user_protect(ph->vaddr, ph->memsz, ph->flags & 1, ph->flags & 2);
        if (ph->vaddr + ph->memsz > max_end) max_end = ph->vaddr + ph->memsz;
    }
    elf_brk_end = max_end;
    return eh->entry;
}

/* ============================================================
 * v1.13 — 流式 ELF 装载（大程序专用）
 * glibc 静态程序 700KB+，内核堆只有 64KB，装不下一整个镜像。
 * 改成边读盘边装：每个 PT_LOAD 段直接从磁盘分块读进它自己的
 * 虚拟地址（用户区页表已整段映射，内核可直接写），bss 清零。
 * ============================================================ */
static u8 bounce[8192];      /* 16 扇区弹跳缓冲（内核数据区） */

/* v1.79：ELF 源盘选择。0=主通道主盘（默认），1=主通道从盘，
   2=副通道主盘（/ffx/ 火狐仓）。shell 的 ffx 命令装 firefox-bin
   前置 2，装完清回 0。走全局而不是改一串函数签名，动静最小。 */
int elf_src_disk = 0;

/* v1.81：PIE 主程序装载基址。firefox-bin 是 ET_DYN，段 vaddr 从
   0 起；装到 16MB 处（用户区内、ld.so 的 INTERP_BASE 8MB 上方，
   互不踩）。brk/mmap 起点都按装载后的绝对地址推，天然错开。 */
#define PIE_LOAD_BASE 0x1000000UL

static long stream_read_d(u32 lba, u64 off, u8 *dst, u64 n, int slave);
static long stream_read(u32 lba, u64 off, u8 *dst, u64 n) { return stream_read_d(lba, off, dst, n, 0); }
static u64 load_segments_sl(u32 lba, const struct elf_ehdr *eh, u64 base, u64 lo, u64 hi, int slave);
static long load_segments(u32 lba, const struct elf_ehdr *eh, u64 base, u64 lo, u64 hi) { return load_segments_sl(lba, eh, base, lo, hi, 0); }

/* 从 lba+offset 处把文件字节流式搬进 dst（走弹跳缓冲，不要求
   目的地对齐），最多 n 字节。返回搬了多少，负数 = 读盘失败。 */
static long stream_read_d(u32 lba, u64 off, u8 *dst, u64 n, int slave) {
    /* v1.79：disk3 火狐仓——ffstore_read 自带流式弹跳，直接整段交给他 */
    if (elf_src_disk == 2)
        return ffstore_read(lba, off, dst, (u32)n) < 0 ? -1 : (long)n;
    u64 done = 0;
    while (done < n) {
        u32 sec = lba + (u32)((off + done) / 512);
        u32 skip = (u32)((off + done) & 511);
        u32 nsec = 16;
        if ((u64)skip + (n - done) < (u64)nsec * 512)
            nsec = (u32)((skip + (n - done) + 511) / 512);
        if (slave ? ata2_read_sectors(sec, nsec, bounce) : ata_read_sectors(sec, nsec, bounce)) return -1;
        u64 chunk = (u64)nsec * 512 - skip;
        if (chunk > n - done) chunk = n - done;
        for (u64 k = 0; k < chunk; k++) dst[done + k] = bounce[skip + k];
        done += chunk;
    }
    return (long)done;
}

/* 装载所有 PT_LOAD 段（vaddr 加 base 偏移），段地址必须在
   [lo, hi) 之间；返回最大结束地址，失败返回 0。 */
static u64 load_segments_sl(u32 lba, const struct elf_ehdr *eh, u64 base, u64 lo, u64 hi, int slave) {
    u64 max_end = 0;
    const u8 *p = (const u8 *)eh + eh->phoff;
    for (int i = 0; i < eh->phnum; i++, p += eh->phentsize) {
        const struct elf_phdr *ph = (const struct elf_phdr *)p;
        if (ph->type != 1) continue;
        u64 va = base + ph->vaddr;
        if (va < lo || va + ph->memsz > hi) return 0;
        u8 *dst = (u8 *)va;
        /* v1.89.20：停滞案探针——glxtest 卡装载时串口只剩最后一段，
         * 每段装完留一行，卡点一眼可见（SMP 下多任务混打带 task 号） */
        serial_puts("[elfsl] t"); serial_putint(sched_cur_task());
        serial_puts(" seg"); serial_putint(i);
        serial_puts(" va="); serial_puthex64(va);
        serial_puts(" fsz="); serial_puthex64(ph->filesz);
        serial_puts("\n");
        if (stream_read_d(lba, ph->offset, dst, ph->filesz, slave) < 0) return 0;
        for (u64 k = ph->filesz; k < ph->memsz; k++)
            dst[k] = 0;                          /* bss 清零 */
        /* v1.34：按段属性上 W^X 锁（PF_X=1 执行，PF_W=2 写） */
        vm_user_protect(va, ph->memsz, ph->flags & 1, ph->flags & 2);
        if (va + ph->memsz > max_end) max_end = va + ph->memsz;
    }
    return max_end;
}

u64 elf_load_disk_sl(u32 lba, int slave);
u64 elf_load_disk_sl(u32 lba, int slave) {
    static u8 hdr[2048];
    if (elf_src_disk == 2) { if (ffstore_read(lba, 0, hdr, 2048) < 0) return 0; }
    else if (slave ? ata2_read_sectors(lba, 4, hdr) : ata_read_sectors(lba, 4, hdr)) return 0;     /* 头 + 程序头表 */

    const struct elf_ehdr *eh = (const struct elf_ehdr *)hdr;
    if (eh->ident[0] != 0x7F || eh->ident[1] != 'E' ||
        eh->ident[2] != 'L'  || eh->ident[3] != 'F') return 0;
    if (eh->ident[4] != 2 || eh->machine != 0x3E) return 0;
    if (eh->phentsize != sizeof(struct elf_phdr)) return 0;
    if (eh->phoff + (u64)eh->phnum * eh->phentsize > 2048) return 0;

    /* v1.19 修复：装载前把整个用户区清零。上一个程序退出后留下的
       堆/tcache 链表指针还残留在内存里，不清的话下一个程序一调
       malloc 就会撞上别人的脏链表（unaligned tcache chunk）。
       注意必须放在装载段之前——放装载之后会把刚装好的程序抹掉。
       v1.34：清零前先全部解锁（W^X），不然写不进只读代码页。 */
    vm_user_reset();
    /* v1.89.20：停滞案探针——清零前后各留一行，卡在清零循环一眼可见 */
    serial_puts("[elfsl] t"); serial_putint(sched_cur_task());
    serial_puts(" zeroing\n");
    vm_user_zero_present(USER_BASE, USER_TOP);
    serial_puts("[elfsl] t"); serial_putint(sched_cur_task());
    serial_puts(" zeroed\n");

    /* v1.20：先认一遍 PT_INTERP（类型 3）。动态 ELF 的头里写着
       「请找 /lib64/ld-linux-x86-64.so.2 当中间人」——路径存在
       程序文件里，我们原样抄下来，linux6 命令据此去装 ld.so。 */
    elf_has_interp = 0;
    elf_interp_path[0] = 0;
    const u8 *p = hdr + eh->phoff;
    for (int i = 0; i < eh->phnum; i++, p += eh->phentsize) {
        const struct elf_phdr *ph = (const struct elf_phdr *)p;
        if (ph->type != 3) continue;
        u64 len = ph->filesz;
        if (len > sizeof(elf_interp_path) - 1) len = sizeof(elf_interp_path) - 1;
        for (u64 k = 0; k < len; k++)
            elf_interp_path[k] = (char)hdr[ph->offset + k];
        elf_interp_path[len] = 0;
        elf_has_interp = 1;
        break;
    }

    /* v1.81：PIE 主程序（ET_DYN + PT_INTERP，如 firefox-bin）——
       段 vaddr 全从 0 起，跟 ld.so 一样按 ET_DYN 装到固定基址。
       ET_EXEC（普通 gcc 程序）仍按原样 base=0 装载。 */
    u64 pbase = 0;
    if (eh->type == 3) {
        if (!elf_has_interp) return 0;   /* ET_DYN 没解释器 = 共享库，不收 */
        pbase = PIE_LOAD_BASE;
    }

    u64 max_end = load_segments_sl(lba, eh, pbase, USER_BASE, USER_TOP, slave);
    if (!max_end) return 0;

    elf_brk_end = max_end;
    /* AT_PHDR 要指向装载后镜像里的程序头表（glibc 找 PT_TLS、
       ld.so 找 PT_DYNAMIC 都靠它）：程序头表跟着第一个 LOAD 段走 */
    p = hdr + eh->phoff;
    for (int i = 0; i < eh->phnum; i++, p += eh->phentsize) {
        const struct elf_phdr *ph = (const struct elf_phdr *)p;
        if (ph->type == 1) { elf_phdr_va = pbase + ph->vaddr + eh->phoff; break; }
    }
    elf_phnum = eh->phnum;
    return pbase + eh->entry;
}

/* ============================================================
 * v1.20 — 动态链接器（ld.so）装载
 * ld.so 本身是 ET_DYN（位置无关），段 vaddr 从 0 起，装载时
 * 统一加 base。它被跳进去后会自己给自己打重定位补丁
 * （self-relocation），所以内核只管搬字节，不用懂重定位。
 * ============================================================ */
u64 elf_load_interp(u32 lba, u64 base) {
    static u8 ihdr[2048];
    if (elf_src_disk == 2) { if (ffstore_read(lba, 0, ihdr, 2048) < 0) return 0; }
    else if (ata_read_sectors(lba, 4, ihdr)) return 0;
    const struct elf_ehdr *eh = (const struct elf_ehdr *)ihdr;
    if (eh->ident[0] != 0x7F || eh->ident[1] != 'E' ||
        eh->ident[2] != 'L'  || eh->ident[3] != 'F') return 0;
    if (eh->ident[4] != 2 || eh->machine != 0x3E) return 0;
    if (eh->phentsize != sizeof(struct elf_phdr)) return 0;
    if (eh->phoff + (u64)eh->phnum * eh->phentsize > 2048) return 0;

    /* 先把落脚区清零：fork 副本区可能留着上一次的旧数据
       （v1.34 修复：只解锁 ld.so 自己的落脚区——全局 reset 会把
       主程序刚上好的 W^X 锁一起抹掉，跳进入口就停机） */
    vm_user_reset_range(base, 0x400000UL);
    for (u64 *q = (u64 *)base; q < (u64 *)(base + 0x400000UL); q++)
        *q = 0;

    u64 max_end = load_segments(lba, eh, base, INTERP_BASE, INTERP_BASE + 0x400000UL);
    if (!max_end) return 0;
    /* v1.89.98 段风暴修法（夜场圆桌定案）：把 .dynamic 所在页映射
     * 只读——glibc 见 l_ld_readonly=1 走访问时加基址路径，就地
     * 调整（双加根源）被跳过，双加物理不可能。保守起见本版只改
     * 解释器，exe 的 .dynamic 是否同改上圆桌定。若 glibc 仍尝试
     * 就地写，[wpd] 陷阱逐笔留痕、v1.89.99 单步放行不卡死。 */
    {
        const u8 *ip = (const u8 *)eh + eh->phoff;
        for (int i = 0; i < eh->phnum; i++, ip += eh->phentsize) {
            const struct elf_phdr *dp = (const struct elf_phdr *)ip;
            if (dp->type != 2) continue;             /* PT_DYNAMIC */
            u64 dva = base + dp->vaddr;
            vm_user_dyn_readonly(dva, dp->memsz);
            serial_puts("[dynro] va="); serial_puthex64(dva);
            serial_puts(" sz="); serial_puthex64(dp->memsz);
            serial_puts("\n");
            break;
        }
    }
    /* v1.89.96 [dchk] 段风暴根源判别探针：装完后回读 .dynamic 的
     * DT_RELA/DT_RELR d_ptr（文件原值 0xd60/0xda8，vaddr==文件偏移）。
     * 若读回已是 0x800da8 级单加态 = 重装不完整、残留上一任 ld.so
     * 自举已调整的值（本次自举再加基址即成 0x1000da8 双加态）；
     * 若 = 文件原值 = 装载新鲜，双加发生在 glibc 自举内部，需
     * [wpf] 写者陷阱抓第二遍调整者。 */
    {
        volatile u64 *prela = (volatile u64 *)(base + 0x37ed0UL);
        volatile u64 *prelr = (volatile u64 *)(base + 0x37f50UL);
        serial_puts("[dchk] rela="); serial_puthex64(*prela);
        serial_puts(" relr="); serial_puthex64(*prelr);
        serial_puts("\n");
    }
    /* v1.90.00 [rtchk] RELR 表首查探针：跳转前 dump 运行时内存
     * base+0xda8..0xdd0（RELR 表头 5 字，文件基准 36370/37d88/3fe001/
     * 0/0）与 RELRSZ@0x37f60，并回盘重读同偏移逐字比对——
     * 内存≠盘 = 装载即错（拷贝路径 ffstore_read 嫌疑）；
     * 内存=盘 = 装载新鲜，表内容系跳转后被改（glibc 自举嫌疑）。 */
    {
        volatile u64 *rt = (volatile u64 *)(base + 0xda8UL);
        serial_puts("[rtchk] mem:");
        for (int i = 0; i < 5; i++) { serial_puts(" "); serial_puthex64(rt[i]); }
        serial_puts(" relrsz="); serial_puthex64(*(volatile u64 *)(base + 0x37f60UL));
        serial_puts("\n");
        u64 fbuf[5];
        if (stream_read_d(lba, 0xda8UL, (u8 *)fbuf, 0x28, 0) < 0) {
            serial_puts("[rtchk] disk reread fail\n");
        } else {
            for (int i = 0; i < 5; i++) {
                if (rt[i] != fbuf[i]) {
                    serial_puts("[rtchk] MISMATCH w"); serial_putint(i);
                    serial_puts(" mem="); serial_puthex64(rt[i]);
                    serial_puts(" disk="); serial_puthex64(fbuf[i]);
                    serial_puts("\n");
                }
            }
            serial_puts("[rtchk] diskcmp done\n");
        }
    }
    /* v1.89.97 [wpd] 裁决布防：.dynamic 页（0x837000）设 RO 陷阱，
     * 抓 [dchk] 之后第一个写者——「谁先加 0x800000」的实锤。 */
    vm_watch_arm_dyn(base + 0x37000UL);
    return base + eh->entry;
}

/* v1.20：裸盘 ELF 文件的大小——读头，取所有 LOAD 段的文件尾
   最大值。比 st_size 真值略大（最后一段的 bss 不占文件），
   mmap 多映射一点无害。给 vfs.c 的裸盘文件 fstat 用。 */
u32 elf_rawfile_size(u32 lba) {
    static u8 shdr[2048];
    if (ata_read_sectors(lba, 4, shdr)) return 0;
    const struct elf_ehdr *eh = (const struct elf_ehdr *)shdr;
    if (eh->ident[0] != 0x7F || eh->ident[4] != 2) return 0;
    if (eh->phentsize != sizeof(struct elf_phdr)) return 0;
    if (eh->phoff + (u64)eh->phnum * eh->phentsize > 2048) return 0;
    u64 end = 0;
    const u8 *p = shdr + eh->phoff;
    for (int i = 0; i < eh->phnum; i++, p += eh->phentsize) {
        const struct elf_phdr *ph = (const struct elf_phdr *)p;
        if (ph->type == 1 && ph->offset + ph->filesz > end)
            end = ph->offset + ph->filesz;
    }
    return (u32)end;
}
u64 elf_load_disk(u32 lba) { return elf_load_disk_sl(lba, 0); }
