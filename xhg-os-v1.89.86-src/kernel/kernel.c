/* ============================================================
 * MiniOS v1.1 — C 内核：管道/补全 + 双盘 + ELF + ring 3 用户态
 * kmain 装好中断、页保护、新 GDT（用户段+TSS）和系统调用门后，
 * 直接 iret 进第一个任务（shell）。
 * ============================================================ */
#include "kernel.h"

extern char int80_stub;      /* user.asm：int 0x80 的包装器 */

void kmain(void) {
    /* v1.23：先装中断和页表，再把高分屏点亮——gfx 要借 vm 的
       设备映射把帧缓冲挂进内核地址空间，顺序不能反 */
    idt_init();
    pic_remap();
    timer_init();
    vm_init();           /* 低 2MB 换 4KB 细页，内核只读上锁 */
    kpti_init();         /* v1.60 KPTI：建用户影子页表，ring3 与内核内存隔离 */
    gfx_init();          /* v1.23：VBE 高分屏（映射帧缓冲 + 点亮调色板） */
    console_clear();

    post_run(1);         /* v1.33：开机自检（POST）——九项点名，内存挂了停在这 */

    console_set_color(0x0A);
    printf("XHG OS v1.69 [XHG kernel: ring3 + ELF + pipe + 2nd disk + net + tls13 + localai + sched]\n");

    console_set_color(0x0F);
    printf("Booting C kernel in long mode...\n");

    if (gfx_ok)
        printf("framebuffer %dx%dx32 (scale %d, logical %dx%d).\n",
               gfx_w * gfx_scale, gfx_h * gfx_scale, gfx_scale, gfx_w, gfx_h);
    else
        printf("VBE high-res not available, fallback mode.\n");

    mm_init();
    fs_io_buf_init();  /* v1.47：64KB 搬运缓冲搬进堆，BSS 让位给 SHA-384/512 锚点 */
    fs_init();
    mfs_mount();         /* v1.15：挂载磁盘文件系统（没格式化就自动格） */
    gdt_user_init();     /* v1.1：新 GDT——用户段 + TSS（系统调用内核栈） */
    idt_set_gate_user(0x80, &int80_stub);   /* v1.1：系统调用门（DPL=3） */
    linuxabi_init();     /* v1.12：开 syscall 指令，装 Linux 兼容层翻译官 */
    net_init();          /* v1.2：找网卡、修映射、起链路（没卡也不挡开机） */
    smp_init();          /* v1.63：SMP 多核地基（v1.64 加影子栈初始化于 sched）——LAPIC + MADT 数核 + AP 蹦床唤醒 */
    gdt_sentinel_boot(); /* v1.89.61：风暴哨兵基线——必须在 gdt_user_init/idt_set_gate_user 全定型之后落印，否则误报 I/J/K */
    /* 注意：这里不能 sti！任务还没建好，计时器一来调度器会切向空栈。
       任务的现场 RFLAGS 自带 IF=1，iret 进任务时中断自然打开。 */

    console_set_color(0x0B);
    printf("IDT ready, PIT @100Hz, kernel text read-only, 32 files.\n");
    printf("ring 3 ready: user code 0x20, TSS loaded, int 0x80 open.\n");

    console_set_color(0x0E);
    printf("Type 'help' for commands.\n");

    /* v1.64：销账——健康走到这里说明全部初始化都过了。之前每次
       开机 stage2 都在账本记一笔「尝试中」，半路崩了就销不了账，
       下次开机自动进修复模式（用户定的规矩：第一次进不去，第二次
       进修复）。这里把账清零，下次正常开机。
       v1.74.1 重大修复：账本 LBA 必须与 stage2/rescue 的 450 一致。
       v1.73 时代内核只有 386 扇区，旧账本位 LBA 398 在镜像后的空档，
       写那里没事；v1.74 内核长到 394 扇区（LBA 9~402），LBA 398 落进
       镜像体内——每次健康开机销账，反而把软盘上自己的镜像踩 4 字节，
       下次开机 stage2 体检必挂、永久进救援（v1.74 夜班引导悬案真凶）。
       教训：账本位置是全系统约定，改一处必须三处同改。 */
    {
        static u8 flagbuf[512];
        for (int i = 0; i < 512; i++) flagbuf[i] = 0;
        *(u32 *)(flagbuf + 0) = 0x58475358u;   /* 账本 magic，与 stage2 相约 */
        *(u32 *)(flagbuf + 4) = 0;             /* fail_count = 0 */
        if (ata_write_sectors(450, 1, flagbuf))
            printf("[boot] warn: cannot clear boot flag (LBA 450).\n");
    }

    console_set_color(0x0F);
    tasks_init();        /* iret 进 shell，中断随之打开，不返回 */

    for (;;)
        asm volatile("hlt");
}
