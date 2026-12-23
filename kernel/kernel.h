/* MiniOS v0.8 公共头文件 */
#pragma once

typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned int   u32;
typedef unsigned long  u64;
typedef signed char    i8;
typedef short          i16;
typedef int            i32;
typedef long           i64;

/* ---- console.c ---- */
void console_clear(void);
void console_set_color(char color);
void console_putc(char c);
void console_puts(const char *s);
void printf(const char *fmt, ...);
void serial_puts(const char *s);   /* v1.85 调试：COM1 串口镜像（-serial file: 落盘） */
void serial_putint(int v);
void serial_puthex64(unsigned long v);  /* v1.89.2 调试：64 位十六进制串口输出 */
extern volatile u32 g_serial_beat;      /* v1.89.25 [hb] 串口活动计数（停滞族心跳采样） */
void console_hold(int on);       /* 1=暂停打印（画图时别往画面上糊字） */
int  console_midrow(void);       /* 光标停在一行中间=1（别的任务好另起一行） */
void console_capture(char *buf, int cap);   /* v1.1：打印改写进管道缓冲区 */
int  console_captured_len(void);            /* 管道里接了多少字节 */
void console_cn(int on);        /* v1.8：中文模式（行高 12，汉字 12x12） */
int  console_cn_on(void);
void speaker_play(u32 freq, u32 ms);   /* v1.65：PC 喇叭方波（beep/开机曲/报错音共用） */

/* ---- v1.33：POST 开机自检（post.c） ---- */
int  post_run(int deep);        /* 1=开机深检（64KB 内存图案），0=shell 浅检；返回失败项数 */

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
u32  gfx_readpixel(int x, int y);  /* v1.53：读一个逻辑像素（0xRRGGBB），投屏用 */
void gfx_dev_info(u32 *w, u32 *h, u32 *pitch_bytes);  /* v1.74：设备分辨率/行距（fbdev 查询用） */
u32  gfx_fb_phys(void);                   /* v1.76：帧缓冲物理地址（/dev/fb0 mmap 用） */
int  gfx_blit(int x, int y, int w, int h, const u32 *src); /* v1.74：用户帧整块上屏（fbdev 后端） */

/* ---- v1.8 中文字库（font_cn.c 生成）：12 宽 x 13 高点阵，
   每行 12 位打包成 2 字节；桌面 v1.10 起也用它画汉字 ---- */
typedef struct { unsigned int cp; unsigned char bits[13*2]; } cn_glyph_t;
extern const cn_glyph_t cn_font[];
int  cn_font_find(u32 cp);

/* ---- v1.8：crypto.c SHA-256（root 密码摘要用） ---- */
void sha256(const u8 *data, u32 len, u8 digest[32]);
void sha256_block(u32 state[8], const u8 block[64]);  /* v1.42: tls13 增量哈希用 */
void sha384(const u8 *data, u32 len, u8 digest[48]);  /* v1.47: x509 链验 SHA-384 根 */
void sha512(const u8 *data, u32 len, u8 digest[64]);  /* v1.47: x509 链验 SHA-512 根 */

/* ---- idt.c ---- */
void idt_init(void);
void idt_set_gate(int n, void *handler);   /* v1.0：挂异常门 */
void idt_set_gate_user(int n, void *handler); /* v1.1：DPL=3 的门（用户态可调） */
void idt_ap_load(void);                    /* v1.62：AP 装同一张 IDT（AP 的 IDTR 复位后是空的） */
void pic_remap(void);
void timer_init(void);

/* ---- vm.c：页级内存保护（v1.0） ---- */
void vm_init(void);                        /* 低 2MB 换细页，内核只读上锁 */
u64  vm_kaslr_base(void);                  /* v1.61：KASLR 物理基址（信箱 0x5810，0=未启用） */
void vm_map_device(u64 phys);              /* v1.2：设备 MMIO 映进内核（2MB 大页） */
void pf_handler(u64 *sp);                  /* 页错误处理（isr.asm 调） */
void default_handler(u64 *sp, int has_ec); /* v1.13：兜底异常（#UD 等），回 shell */
extern u8 g_exc_nest;                      /* v1.89.45：异常嵌套计数（isr.asm 桩入口维护） */
void exc_nest_dump(u64 *sp, int has_ec);   /* v1.89.45：嵌套现行首帧倾倒（isr.asm 调） */
void xgate_blow(u64 rip, u64 cr2);         /* v1.89.64：X 拍一票复位（RAX=RIP/RBX=CR2 后三重故障，noreturn） */
/* ---- v1.34：用户区 W^X（代码页只读可执行，数据页可写禁执行） ---- */
void vm_user_reset(void);                  /* 全部解锁回默认（换程序前调） */
void vm_user_reset_range(u64 va, u64 len); /* 区间解锁（装 ld.so 等局部清场用） */
void vm_user_zero_present(u64 lo, u64 hi); /* v1.89.8：安全清零，跳过未映射页（exec-split arena 子空间） */
void vm_user_protect(u64 va, u64 len, int x, int w);  /* 按段上锁 */
void vm_user_dyn_readonly(u64 va, u64 len);  /* v1.89.98：.dynamic 页 RO 锁（段风暴修法） */
void vm_user_remap_phys(u64 va, u64 len, u64 phys);   /* v1.75：用户页重映射到指定物理页（memfd 共享映射） */
void vm_watch_arm(u64 page);                           /* v1.89.93：RO 陷阱页布防（[wpf] 抓写者） */
void vm_watch_arm_dyn(u64 page);                       /* v1.89.97：.dynamic 页裁决布防（[wpd] 抓第一写者） */
extern u64 g_dyn_watch;                                /* v1.89.97：裁决陷阱页（0=未布防） */
extern u64 g_watch_page;                               /* v1.89.93：当前陷阱页（0=未布防） */
/* ---- v1.79 M5：用户区 B（KASLR 窗口之上，-m 1G 起用） ----
 * 宏定义放公共头：kpti.c 的影子同步也要用同一套边界。 */
#define UB_LO      0x8000000UL    /* B 区底：KASLR 窗口顶（128MB） */
#define UB_HI_MAX  0x3E000000UL   /* B 区顶：992MB（顶部留池和备用） */
#define UB_PTPOOL  0x3F000000UL   /* B 区细页表池（1GB 顶之前，16MB 空地） */
#define UB_PTPOOL_N  512          /* 池上限：B 区满打满算 432 张，留富余 */
u64  vm_region_b_hi(void);                 /* B 区顶（0=未启用；-m 1G 时 0x3E000000） */

/* ---- v1.89.7：页表通用宏上移公共头（proc.c build_exec_cr3 也要用） ---- */
#define NX_BIT     (1UL << 63)          /* 页表禁执行位（要 EFER.NXE 开关） */
#define UPT_DEFAULT (0x007UL | NX_BIT)  /* 用户页表项底座：P|RW|USER|NX */

/* ---- smp.c：SMP 多核地基（v1.62）+ IOAPIC/每核调度（v1.63） ---- */
void smp_init(void);       /* LAPIC + MADT 数核 + AP 蹦床唤醒（kmain 调一次） */
void smp_status(void);     /* shell 查询口：核数、AP 在线数、AP 心跳 */
void irq_eoi(void);        /* v1.63：中断应答统一口（IOAPIC 模式写 LAPIC EOI） */
int  smp_cur_core(void);   /* v1.63：当前核号（0=BSP，1+=AP；LAPIC 未映射时当 BSP） */
extern volatile u32 ap_ticks;    /* AP 心跳（每 tick 一拍） */
extern volatile u32 ap_online;   /* 已上线 AP 数 */
extern volatile u32 sched_ready; /* v1.63：任务表就位闸（sched.c 定义） */
u64  ap_sched_tick(u64 rsp);     /* v1.63：AP 本地定时器进的每核调度器 */
int  sched_core_task(int core);  /* v1.63：某颗核当前拿的任务号（smp 命令用） */

/* ---- v1.34：XHG Turbo X 自研哈希接入（xhg.c） ----
 * 内核指纹封印：构建时算好内核只读区指纹存 LBA 260，
 * 开机 POST 现场重算对暗号，盘上内核被动过一个字节就报警。 */
int  xhg_seal_read(u32 *ro_end_off, u8 digest[32]);   /* 0=读到封印，-1=没有 */
void xhg_kernel_digest(u32 ro_end_off, u8 out[32]);   /* 现场重算内核指纹 */
int  xhg_hash_file(const char *path, u8 out[32]);     /* MFS 文件指纹，-1=没有 */

/* ---- v1.41：tls13.c 内核 TLS 1.3 骨架（X25519/ChaCha20/Poly1305/HKDF） ---- */
int  tls13_selftest(void);                            /* 全套自测，0=全过 */

/* ---- v1.42：内核 TLS 1.3 真握手（RFC 8446 客户端主线） ----
 * 对真实服务器完成握手→发请求→收响应；v1.44 起握手后强制验签。
 * sni 作 SNI 扩展与 Host 头；resp 收应用数据。返回 0=成功。 */
int  tls13_client(u32 ip, u16 port, const char *sni,
                  const char *req, u32 reqlen,
                  u8 *resp, u32 resp_cap, u32 *resp_len);

#define X509_E_HOST    (-6)   /* v1.46：证书与连接主机名不匹配（SAN 核对） */

/* ---- v1.44：X.509 叶子证书验签（RSA PKCS#1 v1.5 + 信任锚 + 有效期） ----
 * msg_body：TLS 1.3 Certificate 消息体（rc_len + u24 列表 + u24 证书长 + DER）；
 * now 为纪元秒（0 跳过有效期检查）。返回 0=TRUSTED，负数=X509_E_*。
 * v1.46：x509_verify_leaf_host 先核对 leaf SAN 与 host（大小写不敏感、
 * 通配符只认最左整标签、无 SAN 拒绝，X509_E_HOST=-6），host 为 NULL 跳过。 */
int  x509_verify_leaf(const u8 *msg_body, u32 body_len, u64 now);
int  x509_verify_leaf_host(const u8 *msg_body, u32 body_len, u64 now,
                           const char *host);
int  x509_selftest(void);                             /* 根自签 KAT+公钥锚+篡改，0=全过 */

/* ---- v1.43：HTTPS 一体化（DNS + TLS 1.3 + 状态行解析） ----
 * host 可为域名（自动 DNS）或点分 IP；req 为完整 HTTP 请求原文。
 * 返回 0=成功（*status 为 HTTP 状态码），负数=TLS13_E_* 错误。 */
int  tls13_http(const char *host, u16 port,
                const char *req, u32 reqlen,
                u8 *resp, u32 resp_cap, u32 *resp_len, int *status);
void tls13_set_sink(int (*fn)(void *, const u8 *, u32), void *ctx);
                                     /* v1.50：流式落盘钩子（正文边收边交回调） */

/* ---- keyboard.c ---- */
void kb_handler(void);
int  kbd_getchar(void);          /* 无按键返回 -1；1=↑ 2=↓ */
int  kbd_avail(void);            /* v1.76：非消耗查询——队列里有没有键（poll/select 控制台就绪用） */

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
/* v1.25：目录操作三件套（getdents64/rename 的底座） */
int  mfs_vstat(int ino, int *type, u32 *size);   /* 类型(T_FILE/T_DIR)+大小 */
int  mfs_vreaddir(int ino, u32 *poff, char *out_name, int *out_type, u32 *out_ino);
int  mfs_rename(const char *oldp, const char *newp);  /* -2 目标已存在，-3 根目录 */

/* ---- localai.c：v1.56 端侧命令翻译模型（int8 定点） ---- */
int  localai_load(void);                            /* 从 /localai.bin 装模型 */
int  localai_run(const char *phrase, char *out, int cap);   /* 人话 -> 命令 */
int  localai_loaded(void);

/* ---- ata.c：读写硬盘（PIO） ---- */
int ata_read_sectors(u32 lba, u32 count, u8 *buf);         /* 0 成功 */
int ata_write_sectors(u32 lba, u32 count, const u8 *buf);  /* 0 成功 */
int ata2_read_sectors(u32 lba, u32 count, u8 *buf);        /* v1.1：第二块盘 */
int ata2_write_sectors(u32 lba, u32 count, const u8 *buf);
int ata3_read_sectors(u32 lba, u32 count, u8 *buf);        /* v1.79：副通道主盘（disk3 火狐仓） */
int ata3_write_sectors(u32 lba, u32 count, const u8 *buf);

/* ---- ffstore.c：disk3 火狐文件仓（v1.79，只读） ---- */
struct ff_ent {
    char name[56];           /* 相对路径，0 结尾 */
    u32 lba;                 /* 数据起始扇区 */
    u32 nsec;                /* 占用扇区数 */
    u32 size;                /* 文件字节数 */
    u32 reserved;
};
struct ff_ent *ffstore_lookup(const char *path);   /* /ffx/xxx → 表内条目，找不到返回 0 */
long ffstore_read(u32 lba, u64 off, u8 *dst, u32 n);
extern int elf_src_disk;   /* elf.c：0=主盘 1=从盘 2=disk3 火狐仓 */

/* ---- disk2.c：第二块硬盘（v1.1） ---- */
void fs_io_buf_init(void);          /* v1.47：堆上分配共享搬运缓冲 */
void disk2_ls(void);
int  disk2_put(const char *name);   /* 内存盘 → 第二块盘，0 成功 */
int  disk2_get(const char *name);   /* 第二块盘 → 内存盘，0 成功 */

/* ---- 程序加载（shell.c 的 run 命令用） ---- */
/* v1.2：网络代码让内核长到 ~30KB，50/64 号扇区会被压到，
   程序区整体后挪：200 号和 400 号（kernel.h 与 build 脚本两处 dd 同步改）
   v1.20：内核长到 102492 字节（201 扇区，占 LBA 2~202），又把 200 号
   压到了——ring0 演示程序再挪到 300 号（老规矩，两处同步改）
   v1.41：内核长到 159844 字节（312 扇区，占 LBA 2~314），300 号被压到
   ——app.bin 盖掉内核尾部，POST Seal 必 TAMPER。再挪到 600 号
   （内核 307KB 前都够用；三份 build 脚本同步改） */
#define PROG_LBA   600             /* ring 0 演示程序（裸二进制）在 600 号扇区 */
#define PROG_SECT  8
#define PROG_ADDR  0x200000UL      /* 程序链接的固定地址 */
#define USER_PROG_LBA  480         /* v1.89.77：从 460 挪来（内核 226040B 尾 LBA 450 + 封印 452 + 账本 453 让位；v1.73 从 400 挪来）——内核镜像长高，
                                    * 封印 440、账本 450 之后干净（与 build 脚本 dd 同步改） */
#define USER_PROG_SECT 32          /* 最多 16KB */
#define USER_STACK_TOP 0x300000UL  /* 用户栈顶（在用户区第二个 2MB 内） */
#define LINUX_PROG_LBA 500         /* v1.12：Linux 静态 ELF 在 500 号扇区 */
#define LINUX_PROG2_LBA 2000       /* v1.13：glibc 静态 ELF 在 2000 号扇区 */
#define LINUX_PROG3_LBA 6000       /* v1.17：glibc 交互程序在 6000 号扇区（2000 段程序有 1535 扇区，3000 会重叠） */
#define LINUX_PROG4_LBA 16896      /* v1.18：glibc 进程家族演示在 16896 号扇区。
                                      v1.71 前 MFS 占主盘 LBA 8192~16394（4MB），
                                      8000 会撞：程序 1544 扇区跨过 8192，开机一
                                      格式化就把镜像里这段程序字节盖成超级块——
                                      v1.17 扇区重叠坑第二回（上次撞 hello2 尾巴）。
                                      v1.71：MFS 整体搬去第二块盘（LBA 2048 起），
                                      主盘 8192 以后空出来了，槽位不动照旧。 */
#define LINUX_PROG5_LBA 19000      /* v1.19：glibc 文件演示在 19000 号扇区
                                      （glibc_fork 占 16896~18440，19000 起干净） */
#define LINUX_PROGDYN_LBA 21000    /* v1.20：动态链接 glibc 程序在 21000 号扇区
                                      （glibc_vfs 约 1500 扇区占 19000~20500，21000 起干净） */
#define RAW_LD_LBA   30000         /* v1.20：动态链接器 ld-linux-x86-64.so.2 在 30000 号扇区 */
#define RAW_LIBC_LBA 31000         /* v1.20：动态库 libc.so.6 在 31000 号扇区（约 4161 扇区） */
#define LINUX_PROGNET_LBA 36000    /* v1.21：glibc 网络演示在 36000 号扇区（libc 尾约 35161，36000 起干净） */
#define LINUX_PROGPIPE_LBA 38000   /* v1.22：glibc 管道演示在 38000 号扇区
                                    * （网络程序约 1537 扇区，尾约 37537，38000 起干净） */
#define LINUX_PROGBB_LBA 55000     /* v1.25：Alpine busybox（静态 musl）在 55000 号扇区
                                    * （安装槽尾约 54800；约 2004 扇区占 55000~57004） */
#define LINUX_PROGFS_LBA 58000     /* v1.25：glibc 目录操作演示在 58000 号扇区
                                    * （busybox 尾约 57004，58000 起干净） */
#define LINUX_PROGENV_LBA 60000    /* v1.29：glibc 环境变量演示在 60000 号扇区
                                    * （glibc_fs 约 1543 扇区，尾约 59543，60000 起干净） */
#define LINUX_PROGSIG_LBA 62000    /* v1.30：glibc 信号演示在 62000 号扇区
                                    * （glibc_env 尾约 61543，62000 起干净） */
#define LINUX_PROGTERMIOS_LBA 64000 /* v1.31：glibc 终端模式演示在 64000 号扇区
                                     * （glibc_sig 尾约 62500，64000 起干净） */
#define RAW_PLUGIN_LBA 66000       /* v1.32：dlopen 演示插件 plugin.so 在 66000 号扇区
                                    * （glibc_termios 约 1550 扇区，尾约 65550，66000 起干净） */
#define LINUX_PROGDLOPEN_LBA 68000 /* v1.32：dlopen 演示（动态链接）在 68000 号扇区
                                     * （plugin.so 很小 <20 扇区，68000 起干净） */
#define WX_TEST_LBA 70000          /* v1.34：W^X 验收程序在 70000 号扇区
                                    * （glibc_dlopen 约 1540 扇区，尾约 69540，70000 起干净） */
#define LINUX_PROGLINKS_LBA 132000 /* v1.76：links 图形版（musl 静态 + libpng，fb 驱动）
                                    * （4.78MB≈9330 扇区，74000 老窝装不下——fbtest 尾
                                    *  约 131534，132000 起干净；镜像随之长到 ~72MB） */
#define LINUX_PROGTLS_LBA 80000    /* v1.40：tls_test（musl 静态 + mbedTLS，HTTPS 客户端）
                                    * （links 尾约 77000，80000 起干净；185KB 约 380 扇区） */
#define LINUX_PROGAI_LBA  81000    /* v1.40：ai 聊天骨架（GLM chat/completions，81000 起） */
#define LINUX_PROGPT_LBA  82000    /* v1.67：glibc pthread 演示（clone/futex/join，82000 起） */
#define LINUX_PROGEP_LBA  84000    /* v1.67：glibc epoll 演示（管道就绪通知，84000 起） */
#define LINUX_PROGSERV_LBA 86000   /* v1.68：glibc echo 服务器演示（bind/listen/accept，86000 起） */
#define LINUX_PROGPOLL_LBA 88000   /* v1.68：glibc poll/select 演示（88000 起，约 1535 扇区，尾 89535） */
#define LINUX_PROGEVT_LBA 101000   /* v1.68：glibc eventfd/timerfd 演示（101000 起）——
                                    * 初版误放 89000，与 poll 尾（89535）重叠 535 扇区，
                                    * 还踩进壁纸 wp1 头部，导致 linuxpoll 崩机；挪到壁纸区后 */
#define LINUX_PROGTFD_LBA 103000   /* v1.68：timerfd 裸调诊断程序（103000 起） */
#define LINUX_PROGSCH_LBA 105000   /* v1.69：调度器验收（wait4/futex 真阻塞，105000 起） */
#define LINUX_PROGSYS_LBA 107000   /* v1.70：兼容层验收（小调用+procfs，sched 尾 106813 之后干净） */
#define WP_RAW_LBA      90000      /* v1.59：壁纸 /wpN.raw 走裸盘 rawtab——MFS 数据区 4MB
                                    * 装不下 10 张 507KB 原图；wp N 在 90000+(N-1)*1013，
                                    * wp10 尾约 100130，64MB 盘（131072 扇区）内干净 */
#define WP_RAW_SECTORS  1013       /* 960x540x1B = 518400B = 1012.5 扇区 */

/* ---- v1.72：系统级 glibc 运行时（动态库装进系统镜像）----
 * 107000 段 glibc_sys 尾约 108535，壁纸尾 100130，109000 起干净。
 * 库名 → 扇区的认领表在 vfs.c libtab，改扇区号两处要同步。 */
#define RAW_LIBM_LBA       109000  /* libm.so.6（约 953KB ≈ 1861 扇区，尾 110861） */
#define RAW_LIBGCC_LBA     111000  /* libgcc_s.so.1（约 183KB ≈ 358 扇区） */
#define RAW_LIBPTHREAD_LBA 113000  /* libpthread.so.0（2.39 起 14KB 小桩） */
#define RAW_LIBDL_LBA      113100  /* libdl.so.2（14KB 小桩） */
#define RAW_LIBRT_LBA      113200  /* librt.so.1（14KB 小桩） */
#define LINUX_PROGMATH_LBA 116000  /* v1.72：libm 动态验收程序（116000 起） */
#define LINUX_PROGV173_LBA 118000  /* v1.73：调用表对齐验收程序（math 尾约 116100 后干净） */
#define LINUX_PROGBENCH_LBA 120000 /* v1.74：性能基准程序（v173 尾约 118200 后干净） */
#define LINUX_PROGGFX_LBA 122000  /* v1.74：fbdev 图形验收（bench 尾后干净） */
#define LINUX_PROGMEM_LBA 124000  /* v1.74 山②：内存管理验收（gfx 约 900KB≈1800 扇区，尾约 123800 后干净） */
#define LINUX_PROGFF_LBA 126000   /* v1.75 山③：火狐地基 syscall 验收（mem 尾约 124800 后干净） */
#define LINUX_PROGWG_LBA 128000   /* v1.75 山④：widget 地基验收（ff 尾约 127805 后干净） */
#define LINUX_PROGFB_LBA 130000   /* v1.76 山⑤：/dev/fb0 帧缓冲设备验收（wg 尾约 129543 后干净） */
#define LINUX_PROGFFX_LBA 142000  /* v1.79：disk3 火狐仓验收（links.gfx 132000 尾约 141560 后干净） */

#define INTERP_BASE  0x800000UL    /* v1.20：ld.so 装载基址（fork 副本区，动态程序不用 fork） */
#define LINUX_STACK_TOP 0x35FF000   /* v1.71：glibc 程序栈顶（用户区最顶，给堆留空间） */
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
void gdt_ap_load(void);                /* v1.89.35：AP 上岗装内核 GDT+TSS */
void gdt_canary_init(void);            /* v1.89.60：ist1 栈底金丝雀落印 */
u64  tss_probe_sum(int which);         /* v1.89.60：TSS 校验和（0=BSP 1=AP） */
u64  ist_canary_bad(void);             /* v1.89.60：ist1 金丝雀验伤（0=完好） */
u64  idt_probe_sum(void);              /* v1.89.60：IDT 校验和 */
void gdt_sentinel_boot(void);          /* v1.89.61：风暴哨兵基线落印（idt_init 后调） */
void storm_sentinel(void);             /* v1.89.61：#DF 送达路径内哨兵（s/I/J/K/L） */
void probe_putc(u64 c);                /* v1.89.61：直写 0x3f8 单字符（isr.asm） */
void probe_puts(const char *s);        /* v1.89.62：直写 0x3f8 字符串（isr.asm，不碰栈） */
void probe_nib(unsigned v);            /* v1.89.82：半字节现算直写脉冲（proc.c，vm.c [pfb] 共用） */
void probe_xs_hit(int which);          /* v1.89.87：user.asm 退出路径劫持抓拍（proc.c，user.asm 调） */
extern const char fx_t_lit[];          /* v1.89.75："[fx] t=" 共用字面量（proc.c 定义，sched.c 直读同址） */
void fbuf_put(u32 tag, const void *src, u32 n);  /* v1.89.79：[fbuf] 非串口内存取证（vm.c，pmemsave 回收） */
extern volatile unsigned int ap_shot_req;  /* v1.89.76：BSP 验尸窗口置旗，AP 见旗即同步拍（sched.c [aps]） */
extern volatile u8 g_in_autopsy;       /* v1.89.63：验尸进行中旗标（X 拍再入闸） */
void kstack_retire(void *base);        /* v1.91.7：内核栈摘指针后进坟场延迟释放 */
void kstack_graveyard_flush(void);     /* v1.91.7：验尸出口统一放坟真释放 */
void probe_xdump(u64 rip, u64 cr2);    /* v1.89.63：X 拍直写倾倒（再入闸触发） */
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
int  futex_wake_addr(u64 uaddr, int n);/* v1.69：唤醒在 uaddr 上排队的至多 n 个等待者 */
void futex_q_purge_slot(int slot);     /* v1.89.47：任务退场/收尸时清它的 futex_q 挂号——
                                          陈旧条目（槽位复用/异常退场不 del）会让同地址
                                          WAKE 点名叫醒错误任务（r122153 判读依据） */
void futex_q_tick(void);               /* v1.91.9：时钟 tick 扫描 futex_q，超时挂号到期
                                          点名唤醒等待者（core0 tick 独家调用） */
extern u64 linux_interp_base;          /* v1.20：ld.so 装载基址（静态程序为 0） */
extern u64 linux_prog_entry;           /* v1.20：主程序入口（auxv AT_ENTRY 用） */
/* v1.89.21 探针：DT_RELR/RELA d_ptr 双重基址加算案——自举重跑轨迹采样。
 * exec interp 成功时登记入口与 pid；时钟中断每逢落在本子进程用户态
 * 就打 RIP，轨迹回卷到入口 = ld.so 自举被重跑（现场重放）铁证。 */
extern volatile u64 g_interp_entry;
extern volatile int g_interp_pid;
u64  linux_stack_init(u64 entry, u64 phdr, u32 phnum);  /* v1.18：搭 glibc 期待的栈（exec 复用） */
/* v1.25：真实 argv——shell 填好再调 linux_exec（busybox ls / 这类） */
extern const char *linux_argv[8];
extern int linux_argc;
/* v1.29：环境变量——shell export 写入，布栈时铺成 envp；execve 捕获用户环境块 */
void linux_env_set(const char *name, const char *val);
const char *linux_env_get(const char *name);
int linux_env_count(void);
const char *linux_env_name(int i);
const char *linux_env_val(int i);
void linux_exec_capture(const char **uargv, const char **uenvp);
void linux_exec_capture_reset(void);
void linux_exec(u64 entry, u64 brk_start, u64 phdr, u32 phnum);  /* v1.13：布置栈并进用户态 */

/* ---- v1.18：进程家族（fork/exec/wait/exit + 信号） ----
 * 主程序（shell 启动的那个）= 42 号进程，跑在 shell 任务上；
 * fork 出来的子进程各占一个调度槽 + 独立内核栈 + 独立页表
 * （用户区虚拟地址不变，物理页挪到 0x800000 起，靠 CR3 切换）。
 * 信号先做默认处置：致命信号在系统调用返回或时钟中断时了断进程。 */
enum { P_FREE = 0, P_RUN, P_ZOMBIE };
struct file;                             /* v1.19：fd 表项，vfs.c 里定义 */
#define NOFILE 256                       /* 每进程最多 256 个打开文件（v1.83：16 不够火狐 XPCOM 装库，EMFILE） */
struct proc {
    int used, state;
    int pid, parent_pid;
    int is_main;
    u64 cr3;                 /* PML4 物理地址 */
    u64 cr3_user;            /* v1.60 KPTI：本地址空间的用户影子 CR3 */
    u64 ursp;                /* syscall 桩存用户 rsp 的槽 */
    u64 *kstack_base;        /* kmalloc 的内核栈，收尸时归还 */
    u64 kstack_top;
    u64 fs_base;             /* TLS（FS.base MSR），切进程时换 */
    int exit_code;           /* 正常退出码；被信号了断时 = 信号号 */
    int killed_sig;          /* 非 0 = 被信号了断 */
    int pending_sig;
    /* v1.30：信号补全——每进程 handler 表 + 阻塞掩码 + 挂起位图。
     * handler[i]=0 默认处置（致命/忽略按老表），=1 SIG_IGN，
     * 其他 = 用户 handler 地址。SIGKILL/SIGSTOP 不可捕获不可阻塞。 */
    u64 sig_handler[32];
    u64 sig_restorer[32];    /* SA_RESTORER 的 restorer 地址（glibc 必带） */
    u64 sig_flags[32];       /* sigaction flags（SA_SIGINFO/NODEFER 判断用） */
    u64 sig_blocked;         /* 阻塞掩码（bit = 信号号-1） */
    u64 sig_pending;         /* 已挂起待投递（有 handler 的信号走这里） */
    u64 brk_min, brk_cur, brk_max;   /* 每进程一份的堆指针 */
    u64 mmap_cur;                    /* 每进程一份的 mmap 区指针 */
    u64 mmap_base, mmap_top;         /* v1.20：mmap 区边界（动态程序挪到高位区） */
    struct file *fds[NOFILE];        /* v1.19：fd 表（0/1/2 = 控制台） */
    /* v1.67：线程——CLONE_VM 共享地址空间的一家人 */
    int is_thread;                   /* 1 = 线程（clone CLONE_VM 造的） */
    int tgid;                        /* 线程组长的 pid（主进程 = 42） */
    u64 child_tidptr;                /* CLONE_CHILD_CLEARTID：退出时清零并唤醒 */
    /* v1.75：robust futex——set_robust_list 登记的链头（用户地址，
     * 线程共享地址空间可直接解引）。线程退场时内核代走一遍链，
     * 把它锁着没放的 futex 打上 OWNER_DIED 并叫醒等待者。 */
    u64 robust_head;
    u64 robust_len;
    /* v1.70：进程工作目录（chdir/getcwd + 相对路径解析）。
     * MFS 只有绝对路径解析，以前所有进程都钉在 "/"；
     * 现在每个进程带一份 cwd，相对路径在 VFS 入口拼成绝对路径。 */
    char cwd[48];                    /* 以 '/' 开头的绝对路径，初始 "/" */
    /* v1.82：本进程可执行文件的绝对路径（如 /ffx/firefox-bin）。
     * firefox-bin 靠 readlink("/proc/self/exe") 定位应用目录——
     * argv[0] 骗不过它，内核必须记账。空串 = 未登记（readlink 回 EINVAL）。 */
    char exe_path[64];
    /* v1.89.3：CLONE_VFORK 语义——vfork 子进程记着挂起中的父任务
     * 调度槽；子 execve 成功或退场时叫醒父（真 Linux 靠内核挂起
     * 父进程直到子 exec/exit，glibc posix_spawn 全指望这个）。
     * -1 = 不是 vfork 子 / 父已放行。 */
    int vfork_waiter;
    /* v1.89.7：exec-split 子标记（页表建在 arena，退场时归还名额） */
    int is_exec_split;
    /* v1.89.86：exec 成功后待首调度标记——调度器见 1 打 [fst] 首拍
     * （pid/rip/cs）并清零，验证 exec 成功≠已调度（04:23 班 [urip]
     * 定谳 glxtest 用户态首拍从未出现）。 */
    int exec_fresh;
};

/* ---- v1.70：procfs 伪文件系统（vfs.c）----
 * /proc/self/cmdline、/proc/cpuinfo、/proc/meminfo、
 * /proc/self/fd（目录）、/proc/<pid>/stat 等，给 busybox ps
 * 和各类真程序当「进程信息窗口」。 */
int  procfs_node(const char *path);        /* 路径 → 节点号，-1 = 不是 procfs 路径 */
int  procfs_is_dir(int node);              /* 1 = 目录节点（/proc 根、/proc/self/fd） */
u32  procfs_fill(int node, char *buf, u32 cap);   /* 生成文件节点内容，返回长度 */
int  procfs_getdents(int node, u32 *poff, char *out_name, int *out_type); /* 逐项读目录，0=完 */
void proc_cwd_set(struct proc *p, const char *path);  /* chdir 落账（校验在 linuxabi） */
const char *proc_cwd_get(struct proc *p);  /* 取 cwd（空档案回 "/"） */
int  proc_pid_after(int prev);             /* 枚举存活 pid（procfs 列目录用），0=完 */
void *proc_by_pid(int pid);                /* 按 pid 找进程档案，0=没有 */
void proc_create_main(void);           /* linux_exec 调：登记主进程 */
extern char proc_pending_exe[64];      /* v1.83：ffx 预写、proc_create_main 落账的 exe 路径 */
int  user_current_uid(void);           /* v1.54：shell 当前身份给兼容层（<0 兜底 1000） */
void *proc_cur(void);                  /* 当前进程，没有返回 0 */
int  proc_cur_is_main(void);
int  proc_cur_pid(void);               /* v1.89.88：探针用当前 pid（无 curp 返 -1） */
void proc_switch_context(void *prev, void *next);  /* 调度器换人时切 CR3/FS/内核栈 */
long proc_do_clone(u64 flags, u64 newsp, u64 ptidp, u64 ctidp, u64 tls, u64 *frame);
void proc_thread_exit(int code);       /* v1.67：线程退场（noreturn） */
void proc_kill_threads(void);          /* v1.67：主进程退场时收掉全家线程 */

/* ---- v1.60：KPTI 内核页表隔离（kpti.c + user.asm/isr.asm 切换桩） ---- */
void kpti_init(void);                  /* 建主空间影子 + 白名单 PT，拧上开关 */
u64  kpti_build_shadow(u64 kern_cr3);  /* 给地址空间建影子 CR3（fork 用） */
void kpti_sync_bregion(u64 kern_cr3);  /* v1.79：B 区 pd 项变化后抄进影子（分裂/重置时调） */
u64  kpti_shadow_main(void);           /* 主空间影子 CR3 */
void kpti_walk_dump(u64 cr3, u64 va, const char *tag); /* v1.91.5 诊断：四级 walk 打印 */
extern u64 kpti_kcr3;                  /* 切换锚点：进内核换它（user.asm 引用） */
extern u64 kpti_ucr3;                  /* 切换锚点：回用户换它 */
extern u64 kpti_scratch;               /* 换表前借存 rax */
extern u64 kpti_on;                    /* C 侧启用开关 */
void proc_task_dead(void *proc);       /* 调度器收尸：归还内核栈 */
long proc_do_fork(u64 *frame);         /* 返回子 pid，负数 = -errno */
long proc_do_wait(u64 wpid, u64 stp);  /* 阻塞等子进程，返回 pid */
long proc_do_kill(u64 pid, u64 sig);
long proc_do_exec(u64 path, u64 *frame);  /* 改写现场直接进新程序 */
void proc_child_exit(int code);        /* noreturn：子进程 exit 的了断路径 */
int  proc_deliver_sig(void);           /* 系统调用返回前查信号，1=进程已了断 */
void proc_exec_split_dead(struct proc *p);  /* v1.89.7：exec-split 子退场还 arena 名额 */
extern u64 g_exec_pd;                 /* v1.89.50 [pdw]：最新 exec arena pd 物理基址（0=无） */
extern u64 g_exec_pml4;               /* v1.89.52 [pw4]：最新 arena PML4 基址（0=无） */
extern u64 g_exec_pdpt;               /* v1.89.52 [pw4]：最新 arena PDPT 基址（0=无） */
u64  proc_fatal_trap(void *proc);      /* 用户态中断帧改道用：返回内核栈顶，0=不致命 */
void proc_sig_exit(void);              /* noreturn，kill_trampoline 调 */
void proc_arch_set_fs(u64 base);       /* arch_prctl 设 TLS 时同步进程档案 */
/* ---- v1.30：信号补全 ---- */
void proc_sig_reset(struct proc *p);           /* exec/建档案：handler 全清默认 */
u64  proc_signal_boundary(u64 *frame, u64 ret);/* syscall 返回边界：投递用户 handler/致命 */
int  proc_deliver_user_timer(u64 *F);          /* 时钟中断用户态帧投递，1=已投递 */
long proc_do_sigreturn(u64 *frame);            /* rt_sigreturn：从信号帧恢复现场 */
/* ---- v1.89.54 [kn]：内核栈底金丝雀 ---- */
void proc_kn_paint(struct proc *p);            /* 建档刷印（fork/clone 调） */
void proc_kn_audit(void);                      /* tick 抽查（sched.c core0 调） */
/* ---- v1.89.55 [fx]：崩场验尸（vm.c 致命异常路径调） ---- */
void proc_autopsy(void);                       /* reset 前全套体检：curp/栈底魔数/arena 条目 */
/* ---- v1.31：termios 终端模式 ---- */
void termios_reset(void);                      /* linux_exec 起点：恢复默认 cooked 模式 */
int  termios_ioctl(u64 cmd, u64 arg);          /* TCGETS/TCSETS，0 或 -ENOTTY */
int  termios_echo(void);                       /* lflag ECHO 位 */
int  termios_canon(void);                      /* lflag ICANON 位 */
int  termios_isig(void);                       /* lflag ISIG 位 */
int  termios_vmin(void);                       /* c_cc[VMIN]（0 按 1 处理） */
int  termios_vtime(void);                      /* c_cc[VTIME] */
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
long vfs_pwrite(int fd, const void *buf, u32 n, u64 off); /* v1.70：定偏移写（pwrite64 底座） */
long vfs_access(const char *path, int mode);  /* v1.70：access(2)，存在性检查 */
long vfs_chdir(const char *path);             /* v1.70：chdir，切进程工作目录 */
long vfs_getdents64(int fd, void *dirp, u32 count);  /* v1.25：目录项批量读 */
long vfs_mkdir(const char *path);             /* v1.25 */
long vfs_rmdir(const char *path);             /* v1.25 */
long vfs_unlink(const char *path);            /* v1.25 */
long vfs_rename(const char *oldp, const char *newp); /* v1.25 */
long vfs_pipe(int *fildes);                         /* v1.22：发一根管道（读/写两端） */
int  vfs_pipe_ready(int fd);                        /* v1.67：epoll 用——管道读端有货或已见 EOF */
/* ---- v1.75：memfd + inotify（山③火狐地基）---- */
long vfs_memfd_create(void);                        /* memfd_create：匿名内存文件 fd */
int vfs_fb_info(int fd, u32 *phys, u32 *w, u32 *h, u32 *pitch, u32 *size);  /* v1.76：/dev/fb0 设备参数 */
int vfs_console_fd(int fd);                         /* v1.76：fd 是控制台？（ioctl 分流用） */
long vfs_memfd_ftruncate(int fd, u64 len);          /* ftruncate：memfd 定长（分配池内存） */
u64  vfs_memfd_phys(int fd);                        /* mmap 用：memfd 物理基址（0=不是 memfd） */
int  vfs_is_memfd(int fd);                          /* ftruncate 分流：这个 fd 是不是 memfd */
long vfs_inotify_init(void);                        /* inotify_init/init1：监听 fd */
long vfs_inotify_add_watch(int fd, const char *path); /* 返回 watch 描述符 */
long vfs_inotify_rm_watch(int fd, int wd);
long vfs_dup2(int oldfd, int newfd);                /* v1.22：fd 分身（newfd<0 = dup 找空格） */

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
int  net_ping6_to(const char *target); /* v1.39：ping6 <addr>，NDP 解析任意 v6 地址 */
int  net_parse_ip6(const char *s, u8 *out);   /* v1.39：认 IPv6 字面地址（支持 ::） */
void net_print_ip6(const u8 *ip);    /* v1.39：按 RFC 5952 压缩写法打印地址 */
int  net_v6_slaac(void);             /* v1.39：RS/RA 领全球地址，0 成功 */
int  net_my_v6(u8 *out);             /* v1.39：报 SLAAC 地址（1=已领，0=没有） */
int  net_my_ll(u8 *out);             /* v1.39：报链路本地地址 */
int  net_ndp_resolve(const u8 *target, u8 *out, u32 timeout); /* v1.39：IPv6 的 ARP */
int  net_dns6(const char *name, u8 *out16);   /* v1.39：查 AAAA 记录 */
int  net_dns(const char *name);      /* dns 命令：UDP 问 10.0.2.3:53 换 IP */
int  net_udp_send_to(const u8 dst_ip[4], u16 sport, u16 dport, const u8 *payload, u32 plen); /* v1.78：SOCK_DGRAM 发包 */
void sock_udp_deliver(u16 sport, u16 dport, u32 src_ip, u16 src_port, const u8 *p, u16 n); /* v1.78：UDP 收包入 socket 环 */
void net_dns_dump(void);             /* v1.37：报内置 DNS 库家底（表+缓存） */
void net_dns_cache_put(const char *name, u32 ip); /* v1.46：dns add 手工钉域名 */
int  net_dns_set_server(const char *ipstr, int which); /* v1.38：换主/备 DNS */
int  net_set_ip(const char *ipstr);  /* ip 命令：内网卡静态地址 + 开路由模式 */
void net_nat_info(void);             /* nat 命令：看翻译登记表 */
int  net_chat_send(const char *msg); /* say 命令：两机聊天，UDP 7777 */
void net_chat_name(const char *n);  /* v1.11：改聊天署名（name 命令） */
/* ---- v1.10：TCP + web 浏览器 ---- */
u32  net_my_ip(void);                /* 外网卡领到的地址（0 = 还没领） */
int  net_gw_mac(u8 *out);            /* 网关 MAC（缓存或现问 ARP） */
u32  net_dns_ip(void);               /* 最近一次 DNS 查到的地址 */
int  net_parse_ip(const char *s, u32 *out);  /* v1.35：认数字地址，-1=不是 */
int  net_ip_send(int card, const u8 *dst_mac, u32 src_ip, u32 dst_ip,
                 u8 proto, const u8 *payload, u32 plen); /* IPv4 发送 */
int  net_ip6_send(const u8 *dst_mac, const u8 *src, const u8 *dst,
                  u8 nh, u8 hop, const u8 *payload, u32 plen); /* v1.39：IPv6 发送 */
int  tcp_connect(u32 ip, u16 port);  /* 三次握手，0 成功 */
int  tcp_connect6(const u8 *ip6, u16 port); /* v1.39：IPv6 三次握手（NDP 解析） */
int  tcp_send(const u8 *data, u32 len);   /* 发数据（等回执+重发） */
int  tcp_recv(u8 *out, u32 max, u32 timeout); /* 收数据，0=对方说完了 */
int  tcp_ready(void);                         /* v1.67：epoll 用——有数据可收或对方已挂 */
int  tcp_writable(void);                      /* v1.77：poll/select 写就绪——连接建立且对方没挂 */
int  tcp_accept_pending(void);                /* v1.68：监听 fd 门口有没有客人（poll/epoll POLLIN） */
u32  tcp_peer_ip(void);                       /* v1.68：getpeername 用——对方 IP（大端存法） */
u16  tcp_peer_port(void);                     /* v1.68：getpeername 用——对方端口 */
void shell_run_capture(const char *cmd, char *out, int outmax);   /* v1.67：桌面终端窗跑命令 */
void tcp_close(void);                /* 发 FIN 挂电话（服务器模式挂完回 LISTEN） */
int  tcp_listen(u16 port);           /* v1.35：开门守端口（服务器模式） */
int  tcp_accept(u32 timeout);        /* v1.35：等客人上门，0=接到了 */
void tcp_stop(void);                 /* v1.35：打烊，退出服务器模式 */
void tcp_recv_seg(int card, const u8 *ip4, const u8 *seg, u32 seglen);
                                     /* net.c 收到 TCP 段的钩子 */
void tcp_recv_seg6(int card, const u8 *ip6, const u8 *seg, u32 seglen);
                                     /* v1.39：net.c 收到 IPv6 TCP 段的钩子 */
void net_web(const char *url);       /* web 命令：HTTP GET + 文本渲染 */
void net_wget(const char *url, const char *file);
                                     /* v1.24 wget 命令：HTTP GET 下载存 MFS */
int  web_https_save(const char *host, u16 port, const char *req, u32 reqlen,
                    const char *file, u32 *body_len, int *status);
                                     /* v1.50：https 流式落盘（0 成功 1 非200 <0 失败） */
void net_httpd(void);                /* v1.35 serve 命令：迷你网页服务器 */
void net_castd(void);                /* v1.53 cast 命令：投屏服务原型（uid 1000 专属） */
/* ---- v1.7：桌面（antiX 风格）+ PS/2 鼠标 ---- */
void mouse_init(void);               /* 开辅助口 + 放行 IRQ12 + 允许上报 */
void mouse_poll(void);               /* 轮询：从 0x60 取鼠标字节喂包 */
void mouse_delta(int *dx, int *dy);  /* 取累计位移（取完清零） */
int  mouse_btn(void);                /* bit0=左键 bit1=右键 */
void desktop_run(void);              /* desktop 命令：进图形桌面 */
int  desktop_wallpaper(int n);       /* v1.59：换壁纸（0=默认渐变，1..10=MFS /wp/n.raw），0 成功 */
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
u64 rtc_wall_secs(void);         /* v1.40：CMOS RTC → Unix 纪元秒（真实墙钟） */
void tasks_init(void);           /* 初始化并启动第一个任务，不返回 */
u64  sched_tick(u64 rsp);
void sched_list(void);           /* 打印任务表 */
int  sched_spawn(void (*fn)(void));  /* 现场造个新任务，返回任务号，-1 失败 */
void sched_hold(int on);         /* 1=禁止任务切换（打印关键区用，v1.29 起嵌套计数） */
void sched_hold_release(void);   /* v1.29：彻底解除切换封锁（用户程序上 CPU 前） */
int  sched_kill(int n);          /* v1.0：收掉任务，0 成功 */
int  sched_info(int i, const char **name, int *prio, int *running);
                                 /* v1.59：任务管理器用——读 i 号任务，1=在位 */
int  sched_setprio(int n, int p);/* v1.0：调优先级 1-5 */
int  sched_free_slot(void);      /* v1.18：找空调度槽（2 号起），没有 -1 */
int  sched_add_task(void *proc, u64 runtime_rsp, void (*rip)(void), const char *name);
void sched_kill_by_proc(void *proc);   /* v1.67：按档案指针对号标记任务死亡 */
void sched_task0_set_proc(void *proc); /* v1.67：主进程档案挂 shell 任务，proc_create_main 调 */
                                 /* v1.18：登记进程任务（现场由 proc.c 画好） */
void sched_mark_dead(void);      /* v1.18：当前任务跑完了，下个 tick 收尸 */
int  sched_cur_task(void);       /* v1.18：当前任务号 */

/* ---- v1.69：阻塞/唤醒状态机 ----
 * 任务两态：可跑（READY，含正在跑的）与阻塞（BLOCKED，调度器
 * 跳过不排班）。阻塞的任务不烧时间片；被叫醒时拿到全新时间片。
 * 约定：谁等条件谁先 sched_block 挂名，条件成立的一方叫醒它。 */
void sched_block(const char *chan);      /* 当前任务阻塞，挂上等待通道名 */
void sched_wake_slot(int slot);          /* 按任务号唤醒 */
void sched_wake_proc(void *proc);        /* 按进程档案唤醒（wait4 的爹） */
int  sched_task_blocked(int slot);       /* 查某任务是否阻塞（诊断用） */

/* ---- v1.64：影子栈（CET 软件版，shstk.c） ----
 * 受保护函数用 SHSTK_ENTER/SHSTK_RET 包住：入口把返回地址抄进
 * 影子栈，返回前对账；对不上走 shstk_breach 报警收人。 */
void shstk_init(void);
void shstk_reset(int task);            /* 槽位新建/收尸时清账 */
void shstk_push_cur(u64 ret);          /* 入口：抄一份返回地址 */
int  shstk_check_cur(u64 ret);         /* 返回前对账，1=被改 */
void shstk_breach(void);               /* 抓到篡改：报警收人（不返回） */
void shstk_status(void);               /* shstk 命令：报家底 */
int  shstk_violations(void);
void shstk_attack_task(void);          /* 攻击演示任务 */
void shstk_demo(void);                 /* 良性对账 + 放出攻击任务 */
/* memory clobber 是命门：没有它 GCC 会把入口和出口两次
 * __builtin_return_address(0) 合并成一次读取（CSE），真栈上的
 * 返回地址被砸了检查还拿着旧值，当场漏检——v1.64 实测踩中。 */
#define SHSTK_ENTER() ({ \
    asm volatile("" ::: "memory"); \
    shstk_push_cur((u64)__builtin_return_address(0)); })
#define SHSTK_RET() ({ \
    asm volatile("" ::: "memory"); \
    shstk_check_cur((u64)__builtin_return_address(0)); })

/* ---- shell.c ---- */
void task_shell(void);
void task_heartbeat(void);
extern char shell_line[256];     /* 当前正在输入的半行（防插行用） */
extern int  shell_len;
int  hb_print_begin(void);       /* 别的任务打印前调用：1=可以打（打完调 end），0=静音期别打 */
void hb_print_end(void);
void hb_set_quiet(int on);       /* v1.77：fb 打开置 1 静音心跳，全部关闭置 0 解除 */

/* ---- ime.c（v1.9 拼音输入） ---- */
const char *ime_lookup(const char *syl);  /* 音节查候选字，没有回 0 */
const char *ime_phrase_lookup(const char *syls);  /* v1.11：整串拼音查词组，没有回 0 */

/* ---- MSR 读写（v1.34 从 proc.c 搬来：vm.c 开 EFER.NXE 也要用） ---- */
static inline void wrmsr(u32 msr, u64 val) {
    u32 lo = (u32)val, hi = (u32)(val >> 32);
    asm volatile("wrmsr" : : "c"(msr), "a"(lo), "d"(hi));
}
static inline u64 rdmsr(u32 msr) {
    u32 lo, hi;
    asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((u64)hi << 32) | lo;
}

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
