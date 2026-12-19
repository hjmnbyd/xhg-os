/* MiniOS v0.8 公共头文件 */
#pragma once

typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned int   u32;
typedef unsigned long  u64;

/* ---- console.c ---- */
void console_clear(void);
void console_set_color(char color);
void console_putc(char c);
void console_puts(const char *s);
void printf(const char *fmt, ...);
void console_hold(int on);       /* 1=暂停打印（画图时别往画面上糊字） */
int  console_midrow(void);       /* 光标停在一行中间=1（别的任务好另起一行） */
void console_capture(char *buf, int cap);   /* v1.1：打印改写进管道缓冲区 */
int  console_captured_len(void);            /* 管道里接了多少字节 */
void console_cn(int on);        /* v1.8：中文模式（行高 12，汉字 12x12） */
int  console_cn_on(void);

/* ---- v1.23：高分屏图形层（gfx.c，VBE 线性帧缓冲） ---- */
#define GFX_MAX_W 960           /* 1080P 除以放大倍数 2 的逻辑宽 */
#define GFX_MAX_H 540           /* 逻辑高 */
extern u32 gfx_pal[256];        /* 逻辑色号 → 0xRRGGBB */
extern int gfx_w, gfx_h;        /* 逻辑分辨率（真实分辨率除以放大倍数） */
extern int gfx_scale;           /* 每个逻辑像素放大的边长 */
extern int gfx_ok;              /* 1 = 高分屏就绪 */
void gfx_init(void);            /* 开机调一次：映射帧缓冲 + 点亮调色板 */
void gfx_putpixel(int x, int y, u8 idx);   /* 画一个逻辑像素（自动放大） */
void gfx_fill(int x0, int y0, int x1, int y1, u8 idx);
void gfx_clear(void);           /* 整屏刷 0 号色 */
void gfx_scroll(int n);         /* 整屏上滚 n 个逻辑像素行 */
void gfx_save_rect(int x, int y, int w, int h, u32 *out);      /* 抠一块背景 */
void gfx_restore_rect(int x, int y, int w, int h, const u32 *in); /* 贴回去 */

/* ---- v1.8 中文字库（font_cn.c 生成）：12 宽 x 13 高点阵，
   每行 12 位打包成 2 字节；桌面 v1.10 起也用它画汉字 ---- */
typedef struct { unsigned int cp; unsigned char bits[13*2]; } cn_glyph_t;
extern const cn_glyph_t cn_font[];
int  cn_font_find(u32 cp);

/* ---- v1.8：crypto.c SHA-256（root 密码摘要用） ---- */
void sha256(const u8 *data, u32 len, u8 digest[32]);

/* ---- idt.c ---- */
void idt_init(void);
void idt_set_gate(int n, void *handler);   /* v1.0：挂异常门 */
void idt_set_gate_user(int n, void *handler); /* v1.1：DPL=3 的门（用户态可调） */
void pic_remap(void);
void timer_init(void);

/* ---- vm.c：页级内存保护（v1.0） ---- */
void vm_init(void);                        /* 低 2MB 换细页，内核只读上锁 */
void vm_map_device(u64 phys);              /* v1.2：设备 MMIO 映进内核（2MB 大页） */
void pf_handler(u64 *sp);                  /* 页错误处理（isr.asm 调） */
void default_handler(u64 *sp, int has_ec); /* v1.13：兜底异常（#UD 等），回 shell */

/* ---- keyboard.c ---- */
void kb_handler(void);
int  kbd_getchar(void);          /* 无按键返回 -1；1=↑ 2=↓ */

/* ---- mm.c：简单内存分配器 ---- */
void mm_init(void);
void *kmalloc(u32 n);            /* 没空间返回 0 */
void kfree(void *p);
void mem_stats(u32 *total, u32 *used, u32 *free_);

/* ---- fs.c：内存盘文件系统 ---- */
void fs_init(void);
int  fs_write(const char *name, const char *text);  /* 0 成功，-1 满，-2 没内存 */
const char *fs_read(const char *name);              /* 没有返回 0 */
int  fs_del(const char *name);                      /* 没有返回 -1 */
void fs_ls(void);

/* ---- v1.15：MFS 磁盘文件系统（真落盘，重启还在） ---- */
void mfs_mount(void);                       /* 开机挂载，没格式化就自动格 */
int  mfs_format(void);
int  mfs_mkdir(const char *path);           /* 0 成功，-2 已存在，-3 inode 满 */
int  mfs_ls(const char *path);              /* -1 路径不存在或不是目录 */
int  mfs_write_file(const char *path, const void *data, u32 len);
int  mfs_read_file(const char *path, void *buf, u32 cap);   /* 返回字节数 */
int  mfs_rm(const char *path);              /* -2 根目录，-3 目录非空 */
void mfs_info(void);
/* v1.19：VFS 用的流式接口（按 inode 粒度，vfs.c 调） */
int  mfs_vfs_lookup(const char *path);      /* 路径 → inode 号，-1 没有 */
int  mfs_vfs_create(const char *path);      /* 新建文件返回 inode 号 */
int  mfs_vsize(int ino);                    /* 文件大小，-1 不是文件 */
int  mfs_vread(int ino, u32 off, void *buf, u32 len);
int  mfs_vwrite(int ino, u32 off, const void *buf, u32 len);
int  mfs_vtruncate(int ino);                /* 清空文件 */
/* v1.25：目录遍历与文件操作补齐（busybox ls / glibc_fs 用） */
int  mfs_vstat(int ino, u32 *size, int *type);              /* type 1=文件 2=目录 */
int  mfs_vreaddir(int ino, int idx, char *name_out, u32 *ent_ino); /* 第 idx 个目录项 */
int  mfs_vrename(const char *oldp, const char *newp);       /* 根目录禁改 */

/* ---- ata.c：读写硬盘（PIO） ---- */
int ata_read_sectors(u32 lba, u32 count, u8 *buf);         /* 0 成功 */
int ata_write_sectors(u32 lba, u32 count, const u8 *buf);  /* 0 成功 */
int ata2_read_sectors(u32 lba, u32 count, u8 *buf);        /* v1.1：第二块盘 */
int ata2_write_sectors(u32 lba, u32 count, const u8 *buf);

/* ---- disk2.c：第二块硬盘（v1.1） ---- */
void disk2_ls(void);
int  disk2_put(const char *name);   /* 内存盘 → 第二块盘，0 成功 */
int  disk2_get(const char *name);   /* 第二块盘 → 内存盘，0 成功 */

/* ---- 程序加载（shell.c 的 run 命令用） ---- */
/* v1.2：网络代码让内核长到 ~30KB，50/64 号扇区会被压到，
   程序区整体后挪：200 号和 400 号（kernel.h 与 build 脚本两处 dd 同步改）
   v1.20：内核长到 102492 字节（201 扇区，占 LBA 2~202），又把 200 号
   压到了——ring0 演示程序再挪到 300 号（老规矩，两处同步改） */
#define PROG_LBA   300             /* ring 0 演示程序（裸二进制）在 300 号扇区 */
#define PROG_SECT  8
#define PROG_ADDR  0x200000UL      /* 程序链接的固定地址 */
#define USER_PROG_LBA  400         /* v1.1：ELF 用户程序（ring 3）在 400 号扇区 */
#define USER_PROG_SECT 32          /* 最多 16KB */
#define USER_STACK_TOP 0x300000UL  /* 用户栈顶（在用户区第二个 2MB 内） */
#define LINUX_PROG_LBA 500         /* v1.12：Linux 静态 ELF 在 500 号扇区 */
#define LINUX_PROG2_LBA 2000       /* v1.13：glibc 静态 ELF 在 2000 号扇区 */
#define LINUX_PROG3_LBA 6000       /* v1.17：glibc 交互程序在 6000 号扇区（2000 段程序有 1535 扇区，3000 会重叠） */
#define LINUX_PROG4_LBA 16896      /* v1.18：glibc 进程家族演示在 16896 号扇区。
                                      8000 会撞 MFS：MFS 占 LBA 8192~16394（4MB），
                                      程序 1544 扇区跨过 8192，开机一格式化就把
                                      镜像里这段程序字节盖成超级块——v1.17 扇区
                                      重叠坑第二回（上次撞 hello2 尾巴）。 */
#define LINUX_PROG5_LBA 19000      /* v1.19：glibc 文件演示在 19000 号扇区
                                      （glibc_fork 占 16896~18440，19000 起干净） */
#define LINUX_PROGDYN_LBA 21000    /* v1.20：动态链接 glibc 程序在 21000 号扇区
                                      （glibc_vfs 约 1500 扇区占 19000~20500，21000 起干净） */
#define RAW_LD_LBA   30000         /* v1.20：动态链接器 ld-linux-x86-64.so.2 在 30000 号扇区 */
#define RAW_LIBC_LBA 31000         /* v1.20：动态库 libc.so.6 在 31000 号扇区（约 4161 扇区） */
#define LINUX_PROGNET_LBA 36000    /* v1.21：glibc 网络演示在 36000 号扇区（libc 尾约 35161，36000 起干净） */
#define LINUX_PROGPIPE_LBA 38000   /* v1.22：glibc 管道演示在 38000 号扇区
                                    * （网络程序约 1537 扇区，尾约 37537，38000 起干净） */
#define BUSYBOX_LBA 55000          /* v1.25：Alpine busybox 静态 musl（约 2004 扇区）。
                                    * 安装槽 42000+8*1600=54800 之后，55000 起干净 */
#define GLIBC_FS_LBA 58000         /* v1.25：glibc 文件操作演示（busybox 尾 57004 之后） */
#define INTERP_BASE  0x800000UL    /* v1.20：ld.so 装载基址（fork 副本区，动态程序不用 fork） */
#define LINUX_STACK_TOP 0x5FF000   /* v1.13：glibc 程序栈顶（用户区最顶，给堆留空间） */
struct kapi {                      /* 内核借给程序的功能表 */
    void (*printf)(const char *, ...);
    void (*set_color)(char);
    int  (*fs_write)(const char *, const char *);   /* v0.9：写文件 */
    const char *(*fs_read)(const char *);           /* v0.9：读文件 */
    int  (*spawn)(void (*)(void));                  /* v0.9：造新任务 */
    void (*notify)(const char *);                   /* v0.9：后台安全打印 */
    void (*sleep)(u32);                             /* v0.9：睡 n 个 tick */
    /* ---- v1.0 新增（只往后加，老程序不挪位置） ---- */
    int  (*fs_del)(const char *);                   /* 删文件 */
    int  (*mbox_send)(int box, const char *text);   /* 给别的任务捎信 */
    int  (*mbox_recv)(int box, char *out);          /* 取信 */
    u32  (*ticks)(void);                            /* 看一眼系统时间 */
};

/* ---- v1.1：ring 3 用户态 ---- */
void gdt_user_init(void);              /* 重建 GDT：用户段 + TSS */
void enter_user(u64 entry, u64 stack); /* iretq 降级进用户程序（exit 时回来） */
u64  int80_handler(u64 nr, u64 a1, u64 a2, u64 a3, u64 *iret);
void user_resume(void);                /* 用户程序 exit 后的 ring 0 落脚点 */
extern int user_exit_code;
u64  elf_load(const u8 *img);          /* ELF64 装载，返回入口地址 */
u64  elf_load_disk(u32 lba);           /* v1.13：流式装载（大 ELF 边读盘边装） */
extern u64 elf_brk_end;                /* 装载后记录：bss 结尾（brk 起点） */
extern u64 elf_phdr_va;                /* 装载后记录：程序头表地址（auxv 用） */
extern u32 elf_phnum;                  /* 装载后记录：程序头个数 */
/* ---- v1.20：动态链接 ---- */
extern char elf_interp_path[128];      /* 装载后记录：PT_INTERP 里的解释器路径 */
extern int  elf_has_interp;            /* 装载后记录：是不是动态 ELF */
u64  elf_load_interp(u32 lba, u64 base);  /* 流式装载 ET_DYN（ld.so）到 base，返回入口 */
u32  elf_rawfile_size(u32 lba);        /* v1.20：裸盘 ELF 文件大小（vfs fstat 用） */

/* ---- v1.12：Linux 兼容层（syscall 指令 + 翻译官） ---- */
/* linux_syscall 的返回值约定：exit 用特殊值通知汇编走「回 ring 0」路径 */
#define SYSC_EXIT_MAGIC 0x4C494E5558455854ULL   /* "LINUXEXT" */
extern u64 sysc_krsp;   /* user.asm 读：全局 syscall 内核栈顶（主进程用） */
extern u64 sysc_ursp;   /* 主进程的用户 rsp 槽（v1.18 起子进程各有各的） */
void linuxabi_init(void);              /* 开 syscall 指令 + 装翻译官 */
u64  linux_syscall(u64 nr, u64 a1, u64 a2, u64 a3, u64 a4, u64 *frame);  /* Linux 调用 → MiniOS 服务；frame = 内核栈上的 9 寄存器现场（v1.18 fork/exec 要改写它） */
void linuxabi_set_brk(u64 start);      /* v1.13：设程序堆起点 */
void linuxabi_reset_mmap(void);        /* v1.17：mmap 区归零 */
extern u64 linux_interp_base;          /* v1.20：ld.so 装载基址（静态程序为 0） */
extern u64 linux_prog_entry;           /* v1.20：主程序入口（auxv AT_ENTRY 用） */
extern const char *linux_argv[8];      /* v1.25：真实 argv（shell 填，用完清 0） */
extern int linux_argc;                 /* v1.25：0 = 老行为（单参数 minios-prog） */
u64  linux_stack_init(u64 entry, u64 phdr, u32 phnum);  /* v1.18：搭 glibc 期待的栈（exec 复用） */
void linux_exec(u64 entry, u64 brk_start, u64 phdr, u32 phnum);  /* v1.13：布置栈并进用户态 */

/* ---- v1.18：进程家族（fork/exec/wait/exit + 信号） ----
 * 主程序（shell 启动的那个）= 42 号进程，跑在 shell 任务上；
 * fork 出来的子进程各占一个调度槽 + 独立内核栈 + 独立页表
 * （用户区虚拟地址不变，物理页挪到 0x800000 起，靠 CR3 切换）。
 * 信号先做默认处置：致命信号在系统调用返回或时钟中断时了断进程。 */
enum { P_FREE = 0, P_RUN, P_ZOMBIE };
struct file;                             /* v1.19：fd 表项，vfs.c 里定义 */
#define NOFILE 16                        /* 每进程最多 16 个打开文件 */
struct proc {
    int used, state;
    int pid, parent_pid;
    int is_main;
    u64 cr3;                 /* PML4 物理地址 */
    u64 ursp;                /* syscall 桩存用户 rsp 的槽 */
    u64 *kstack_base;        /* kmalloc 的内核栈，收尸时归还 */
    u64 kstack_top;
    u64 fs_base;             /* TLS（FS.base MSR），切进程时换 */
    int exit_code;           /* 正常退出码；被信号了断时 = 信号号 */
    int killed_sig;          /* 非 0 = 被信号了断 */
    int pending_sig;
    u64 brk_min, brk_cur, brk_max;   /* 每进程一份的堆指针 */
    u64 mmap_cur;                    /* 每进程一份的 mmap 区指针 */
    u64 mmap_base, mmap_top;         /* v1.20：mmap 区边界（动态程序挪到高位区） */
    struct file *fds[NOFILE];        /* v1.19：fd 表（0/1/2 = 控制台） */
};
void proc_create_main(void);           /* linux_exec 调：登记主进程 */
void *proc_cur(void);                  /* 当前进程，没有返回 0 */
int  proc_cur_is_main(void);
void proc_switch_context(void *prev, void *next);  /* 调度器换人时切 CR3/FS/内核栈 */
void proc_task_dead(void *proc);       /* 调度器收尸：归还内核栈 */
long proc_do_fork(u64 *frame);         /* 返回子 pid，负数 = -errno */
long proc_do_wait(u64 wpid, u64 stp);  /* 阻塞等子进程，返回 pid */
long proc_do_kill(u64 pid, u64 sig);
long proc_do_exec(u64 path, u64 *frame);  /* 改写现场直接进新程序 */
void proc_child_exit(int code);        /* noreturn：子进程 exit 的了断路径 */
int  proc_deliver_sig(void);           /* 系统调用返回前查信号，1=进程已了断 */
u64  proc_fatal_trap(void *proc);      /* 用户态中断帧改道用：返回内核栈顶，0=不致命 */
void proc_sig_exit(void);              /* noreturn，kill_trampoline 调 */
void proc_arch_set_fs(u64 base);       /* arch_prctl 设 TLS 时同步进程档案 */
extern u64 *cur_ursp_slot;   /* user.asm 读：当前进程的用户 rsp 槽 */
extern u64 cur_kstack_top;   /* user.asm 读：当前进程的 syscall 内核栈顶 */
extern void exit_to_shell(void);       /* user.asm：主进程了断后回 shell */
extern char child_trampoline[];        /* user.asm：子进程第一次上场的落脚点 */
extern char kill_trampoline[];         /* user.asm：致命信号改道的落脚点 */

/* ---- v1.19：fd 表 + VFS（虚拟文件系统） ----
 * 程序拿到的 fd 是自己 fd 表里的格子号；格子指向全局文件池里的
 * 一条「打开文件」记录（控制台或 MFS 磁盘文件）。fork 拷格子，
 * 同一条记录父子共用（偏移也共用，跟真 Linux 一致）。 */
void vfs_proc_init(struct proc *p);            /* 建档案：0/1/2 接控制台 */
void vfs_proc_fork(struct proc *c, struct proc *parent);  /* fork 拷 fd 表 */
void vfs_proc_exit(struct proc *p);            /* 退出：还文件记录 */
long vfs_open(const char *path, int flags);    /* 返回 fd，负数 = -errno */
long vfs_close(int fd);
long vfs_read(int fd, void *buf, u32 n);
long vfs_write(int fd, const void *buf, u32 n);
long vfs_lseek(int fd, long off, int whence);
long vfs_fstat(int fd, void *st);              /* st = x86-64 struct stat，144 字节 */
long vfs_fstatat(int dirfd, const char *path, void *st);
long vfs_pread(int fd, void *buf, u32 n, u64 off);  /* v1.20：定偏移读（不挪 fd 指针） */
long vfs_pipe(int *fildes);                         /* v1.22：发一根管道（读/写两端） */
long vfs_dup2(int oldfd, int newfd);                /* v1.22：fd 分身（newfd<0 = dup 找空格） */
/* v1.25：目录与文件操作（Linux 语义，负数 = -errno） */
long vfs_getdents64(int fd, void *dirp, u32 count); /* getdents64：目录项批量读 */
long vfs_mkdir(const char *path);                   /* mkdir */
long vfs_rmdir(const char *path);                   /* rmdir */
long vfs_unlink(const char *path);                  /* unlink（删文件） */
long vfs_rename(const char *oldp, const char *newp);/* rename */

/* ---- ipc.c：迷你信箱 ---- */
#define MSG_LEN 32
#define BOX_HB   0               /* shell → 心跳 */
#define BOX_SH   1               /* 心跳 → shell */
int mbox_send(int box, const char *text);   /* 信箱满返回 -1 */
int mbox_recv(int box, char *out);          /* 空返回 -1 */

/* ---- v1.2：网络栈（pci.c / e1000.c / net.c） ---- */
void net_init(void);                 /* 找网卡 + 建映射 + 起链路，开机调一次 */
void net_info(void);                 /* net 命令：报 MAC 和 IP */
int  net_dhcp(void);                 /* dhcp 命令：DISCOVER → 领 IP，0 成功 */
int  net_ping(const char *ipstr);    /* ping 命令：ARP 解析 + ICMP echo */
int  net_ping6(void);                /* ping6 命令：RS/RA + SLAAC + ICMPv6 echo */
int  net_dns(const char *name);      /* dns 命令：UDP 问 10.0.2.3:53 换 IP */
int  net_set_ip(const char *ipstr);  /* ip 命令：内网卡静态地址 + 开路由模式 */
void net_nat_info(void);             /* nat 命令：看翻译登记表 */
int  net_chat_send(const char *msg); /* say 命令：两机聊天，UDP 7777 */
void net_chat_name(const char *n);  /* v1.11：改聊天署名（name 命令） */
/* ---- v1.10：TCP + web 浏览器 ---- */
u32  net_my_ip(void);                /* 外网卡领到的地址（0 = 还没领） */
int  net_gw_mac(u8 *out);            /* 网关 MAC（缓存或现问 ARP） */
u32  net_dns_ip(void);               /* 最近一次 DNS 查到的地址 */
int  net_ip_send(int card, const u8 *dst_mac, u32 src_ip, u32 dst_ip,
                 u8 proto, const u8 *payload, u32 plen); /* IPv4 发送 */
int  tcp_connect(u32 ip, u16 port);  /* 三次握手，0 成功 */
int  tcp_send(const u8 *data, u32 len);   /* 发数据（等回执+重发） */
int  tcp_recv(u8 *out, u32 max, u32 timeout); /* 收数据，0=对方说完了 */
void tcp_close(void);                /* 发 FIN 挂电话 */
void tcp_recv_seg(int card, const u8 *ip4, const u8 *seg, u32 seglen);
                                     /* net.c 收到 TCP 段的钩子 */
void net_web(const char *url);       /* web 命令：HTTP GET + 文本渲染 */
void net_wget(const char *url, const char *file);
                                     /* v1.24 wget 命令：HTTP GET 下载存 MFS */
/* ---- v1.7：桌面（antiX 风格）+ PS/2 鼠标 ---- */
void mouse_init(void);               /* 开辅助口 + 放行 IRQ12 + 允许上报 */
void mouse_poll(void);               /* 轮询：从 0x60 取鼠标字节喂包 */
void mouse_delta(int *dx, int *dy);  /* 取累计位移（取完清零） */
int  mouse_btn(void);                /* bit0=左键 bit1=右键 */
void desktop_run(void);              /* desktop 命令：进图形桌面 */
/* ---- v1.5：e1000 双卡驱动 ---- */
int  e1000_card_count(void);
u8  *e1000_mac(int card);
void e1000_init_all(const u32 *bars, int n);
int  e1000_send(int card, const void *data, u32 len);
u32  e1000_recv(int card, void *out);
void e1000_debug(void);              /* 调试探针：收发环现场 */
void net_poll(void);                 /* 收包泵：轮询所有网卡 */
void pci_init(void);                 /* PCI 扫描：找 e1000，最多两张 */

/* ---- sched.c ---- */
extern volatile u32 sys_ticks;   /* 100 tick = 1 秒 */
void tasks_init(void);           /* 初始化并启动第一个任务，不返回 */
u64  sched_tick(u64 rsp);
void sched_list(void);           /* 打印任务表 */
int  sched_spawn(void (*fn)(void));  /* 现场造个新任务，返回任务号，-1 失败 */
void sched_hold(int on);         /* 1=禁止任务切换（打印关键区用） */
int  sched_kill(int n);          /* v1.0：收掉任务，0 成功 */
int  sched_setprio(int n, int p);/* v1.0：调优先级 1-5 */
int  sched_free_slot(void);      /* v1.18：找空调度槽（2 号起），没有 -1 */
int  sched_add_task(void *proc, u64 runtime_rsp, void (*rip)(void), const char *name);
                                 /* v1.18：登记进程任务（现场由 proc.c 画好） */
void sched_mark_dead(void);      /* v1.18：当前任务跑完了，下个 tick 收尸 */
int  sched_cur_task(void);       /* v1.18：当前任务号 */

/* ---- shell.c ---- */
void task_shell(void);
void task_heartbeat(void);
extern char shell_line[128];     /* 当前正在输入的半行（防插行用） */
extern int  shell_len;
void hb_print_begin(void);       /* 别的任务打印前/后调用，保住输入行 */
void hb_print_end(void);

/* ---- ime.c（v1.9 拼音输入） ---- */
const char *ime_lookup(const char *syl);  /* 音节查候选字，没有回 0 */
const char *ime_phrase_lookup(const char *syls);  /* v1.11：整串拼音查词组，没有回 0 */

/* ---- 端口 IO ---- */
static inline void outb(u16 port, u8 val) {
    asm volatile("outb %0, %1" :: "a"(val), "Nd"(port));
}
static inline u8 inb(u16 port) {
    u8 v;
    asm volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
static inline u16 inw(u16 port) {
    u16 v;
    asm volatile("inw %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
static inline void outw(u16 port, u16 val) {
    asm volatile("outw %0, %1" :: "a"(val), "Nd"(port));
}
static inline void outl(u16 port, u32 val) {
    asm volatile("outl %0, %1" :: "a"(val), "Nd"(port));
}
static inline u32 inl(u16 port) {
    u32 v;
    asm volatile("inl %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
