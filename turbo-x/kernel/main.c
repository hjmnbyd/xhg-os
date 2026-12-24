/* XHG Turbo X — kernel main entry. */
#include "xhg.h"

volatile u64 xhg_ticks = 0;
i32          xhg_exit_code = 0;

static void print_boot_info(void)
{
    console_puts(XHG_VERSION_STRING);
    console_puts("\n");
    console_puts("Native 64-bit long-mode kernel\n");
    console_puts("ABI: XHG64 native system calls; Linux compatibility layer disabled\n");
    console_puts("Modules: GDT/IDT, heap, real paging W^X, context switch, wait/wake, PIT timer, preemptive scheduling, MFS/VFS, ELF loader, ring-3 multi-tasking, shell\n");
    vm_print_status();
}

void kmain(void)
{
    console_init();
    gdt_init();
    idt_init();
    mm_init();
    vm_init();
    tasks_init();

    print_boot_info();
    timer_init();

#ifdef XHG_AUTO_TEST
    /* V1.3: kernel spin-task tick preemption regression (test image only). */
    shell_auto_test();
#elif defined(XHG_AUTO_USER)
    /* V1.3: ring-3 user-program regression (test image only). */
    user_launch();
#elif defined(XHG_AUTO_FAULT)
    /* V1.4: ring-3 fault isolation regression (test image only). */
    shell_fault_test();
#elif defined(XHG_AUTO_DISK)
    /* V1.5: disk MFS write/readback regression (test image only). */
    shell_disk_test();
#elif defined(XHG_AUTO_DISK_VERIFY)
    /* V1.5: disk MFS persistence verify (test image only). */
    shell_disk_verify();
#elif defined(XHG_AUTO_DISK_UNLINK)
    /* V1.6: disk MFS unlink + sector reclamation regression (test image). */
    shell_disk_unlink_test();
#elif defined(XHG_AUTO_DISK_UNLINK_VERIFY)
    /* V1.6: unlink persistence verify after a second boot (test image). */
    shell_disk_unlink_verify();
#elif defined(XHG_AUTO_DISK_USER)
    /* V1.7: user-program disk persistence write/readback (test image). */
    shell_disk_user_test();
#elif defined(XHG_AUTO_DISK_USER_VERIFY)
    /* V1.7: user-program disk persistence verify after a second boot. */
    shell_disk_user_verify();
#elif defined(XHG_AUTO_WAIT)
    /* V1.10: ring-3 channel wait/wake regression (test image only). */
    shell_wait_test();
#elif defined(XHG_AUTO_WAIT2)
    /* V1.11: FIFO wake-one + timeout regression (test image only). */
    shell_wait2_test();
#elif defined(XHG_AUTO_SEM)
    /* V1.12: counting semaphore regression (test image only). */
    shell_sem_test();
#elif defined(XHG_AUTO_SEM2)
    /* V1.13: multi-token concurrency, timeout retry and token cap regression. */
    shell_sem2_test();
#elif defined(XHG_AUTO_SEM3)
    /* V1.14: SEM_DESTROY wake + multi-round timeout retry regression. */
    shell_sem3_test();
#elif defined(XHG_AUTO_SEM4)
    /* V1.17: destroy-vs-timeout boundary + destroy/reinit race regression. */
    shell_sem4_test();
#elif defined(XHG_AUTO_DISK_MULTI)
    /* V1.15: multi-file coexistence, bitmap accounting and delete/reuse. */
    shell_disk_multi_test();
#elif defined(XHG_AUTO_DISK_DEFRAG)
    /* V1.16: defrag compaction and tail free-space coalescing. */
    shell_disk_defrag_test();
#elif defined(XHG_AUTO_DISK_CONCURRENT)
    /* V1.18: multi-process concurrent disk write + MFS lock regression. */
    shell_disk_concurrent_test();
#elif defined(XHG_AUTO_FD_LOCK)
    /* V1.19: global fd table lock + concurrent open/close stress. */
    shell_fd_lock_test();
#elif defined(XHG_AUTO_FD_PERPROC)
    /* V1.20: per-process fd table isolation regression. */
    shell_fd_perproc_test();
#elif defined(XHG_AUTO_FD_QUOTA)
    /* V1.21: per-process fd quota (EMFILE) + fd-number reuse regression. */
    shell_fd_quota_test();
#elif defined(XHG_AUTO_FD_LIMIT)
    /* V1.22: configurable per-process fd limit (set_fd_limit) regression. */
    shell_fd_limit_test();
#elif defined(XHG_AUTO_FD_GLOBAL)
    /* V1.23: system-wide fd budget (global cap) regression. */
    shell_fd_global_test();
#elif defined(XHG_AUTO_FD_SEEK)
    /* V1.24: per-fd independent file offset (seek/read/write position) regression. */
    shell_fd_seek_test();
#elif defined(XHG_AUTO_FD_REF)
    /* V1.25: same-file multi-open refcount regression. */
    shell_fd_ref_test();
#elif defined(XHG_AUTO_FD_FILES)
    /* V1.26: distinct-file global budget regression. */
    shell_fd_files_test();
#else
    shell_run_line("help");
#endif

    for (;;)
        asm volatile("hlt");
}
