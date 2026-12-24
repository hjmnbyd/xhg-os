/* XHG Turbo X V1.1 — ring-3 multi-tasking launch.
 *
 * Loads the embedded user programs (u_a.elf, u_b.elf) into separate address
 * spaces, creates user processes, and enters the first one via xhg_iretq_frame.
 * The PIT tick and syscall exit/yield paths switch between them.
 */
#include "xhg.h"

/* Called from the int 0x80 stub after the last user process exits. */
void user_exit_halt(void)
{
    console_puts("\n[user] all user processes exited code=");
    char tmp[12];
    i32 n = 0;
    i64 v = xhg_exit_code;
    if (v < 0) {
        console_putc('-');
        v = -v;
    }
    if (v == 0) {
        console_putc('0');
    } else {
        while (v) {
            tmp[n++] = (char)('0' + v % 10);
            v /= 10;
        }
        while (n > 0)
            console_putc(tmp[--n]);
    }
    console_puts("\n");
    /* V1.4: dump per-process exit codes so the fault auto-test can verify the
     * killed probe's fault code alongside the companion's normal exit. */
    uproc_dump_codes();
#ifdef XHG_AUTO_DISK_CONCURRENT
    /* V1.18: after all concurrent writers exit, verify the disk MFS bitmap and
     * read each c1..c6 file back against its seed pattern. */
    shell_disk_concurrent_verify();
#endif
#ifdef XHG_AUTO_FD_LOCK
    /* V1.19: after all fd-lock stress processes exit, verify disk consistency,
     * read p1..p6 back and check the fd table is free. */
    shell_fd_lock_verify();
#endif
#ifdef XHG_AUTO_FD_PERPROC
    /* V1.20: after all per-process fd isolation processes exit, verify disk
     * files and check every per-process table is free. */
    shell_fd_perproc_verify();
#endif
#ifdef XHG_AUTO_FD_QUOTA
    /* V1.21: after the quota stress process exits, verify disk and free tables. */
    shell_fd_quota_verify();
#endif
#ifdef XHG_AUTO_FD_LIMIT
    /* V1.22: after the fd-limit process exits, verify disk and free tables. */
    shell_fd_limit_verify();
#endif
#ifdef XHG_AUTO_FD_GLOBAL
    /* V1.23: after the global-budget processes exit, verify disk and free tables. */
    shell_fd_global_verify();
#endif
#ifdef XHG_AUTO_FD_SEEK
    /* V1.24: after the seek process exits, verify disk, free tables and content. */
    shell_fd_seek_verify();
#endif
#ifdef XHG_AUTO_FD_REF
    /* V1.25: after the refcount process exits, verify disk, fd/ref tables and content. */
    shell_fd_ref_verify();
#endif
#ifdef XHG_AUTO_FD_FILES
    /* V1.26: after the distinct-file budget process exits, verify disk and tables. */
    shell_fd_files_verify();
#endif
    for (;;)
        asm volatile("hlt");
}

/* In AUTO test modes that run their own harness, user_launch is a stub so the
 * unused u_a..u_d blobs need not be embedded (keeps kernel.bin under 64KB). */
#if defined(XHG_AUTO_TEST) || defined(XHG_AUTO_FAULT) || defined(XHG_AUTO_DISK) || \
    defined(XHG_AUTO_DISK_VERIFY) || defined(XHG_AUTO_DISK_UNLINK) || \
    defined(XHG_AUTO_DISK_UNLINK_VERIFY) || defined(XHG_AUTO_DISK_USER) || \
    defined(XHG_AUTO_DISK_USER_VERIFY) || defined(XHG_AUTO_WAIT) || \
    defined(XHG_AUTO_WAIT2) || defined(XHG_AUTO_SEM) || defined(XHG_AUTO_SEM2) || \
    defined(XHG_AUTO_SEM3) || defined(XHG_AUTO_SEM4) || defined(XHG_AUTO_DISK_CONCURRENT) || \
    defined(XHG_AUTO_FD_LOCK) || defined(XHG_AUTO_FD_PERPROC) || \
    defined(XHG_AUTO_FD_QUOTA) || defined(XHG_AUTO_FD_LIMIT) || \
    defined(XHG_AUTO_FD_GLOBAL) || defined(XHG_AUTO_FD_SEEK) || \
    defined(XHG_AUTO_FD_REF) || defined(XHG_AUTO_FD_FILES)
void user_launch(void) { /* AUTO harness owns launch */ }
#else
/* Embedded user ELF blobs produced by objcopy in build.sh. */
extern const u8 _binary_u_a_elf_start[];
extern const u8 _binary_u_a_elf_end[];
extern const u8 _binary_u_b_elf_start[];
extern const u8 _binary_u_b_elf_end[];
extern const u8 _binary_u_c_elf_start[];
extern const u8 _binary_u_c_elf_end[];
extern const u8 _binary_u_d_elf_start[];
extern const u8 _binary_u_d_elf_end[];

void user_launch(void)
{
    uproc_init();

    u64 a_size = (u64)_binary_u_a_elf_end - (u64)_binary_u_a_elf_start;
    i32 pa = uproc_create("u_a", _binary_u_a_elf_start, a_size);
    if (pa < 0) {
        console_puts("u_a create failed: ");
        console_puts("?\n");
        return;
    }

    u64 b_size = (u64)_binary_u_b_elf_end - (u64)_binary_u_b_elf_start;
    i32 pb = uproc_create("u_b", _binary_u_b_elf_start, b_size);
    if (pb < 0) {
        console_puts("u_b create failed\n");
        return;
    }

    /* V1.2: file writer u_c and file reader u_d share the kernel MFS. */
    u64 c_size = (u64)_binary_u_c_elf_end - (u64)_binary_u_c_elf_start;
    i32 pc = uproc_create("u_c", _binary_u_c_elf_start, c_size);
    if (pc < 0) {
        console_puts("u_c create failed\n");
        return;
    }

    u64 d_size = (u64)_binary_u_d_elf_end - (u64)_binary_u_d_elf_start;
    i32 pd = uproc_create("u_d", _binary_u_d_elf_start, d_size);
    if (pd < 0) {
        console_puts("u_d create failed\n");
        return;
    }

    console_puts("[user] launched pid=");
    char tmp[12];
    i32 pids[4] = { pa, pb, pc, pd };
    for (int k = 0; k < 4; k++) {
        if (k > 0) console_puts(", pid=");
        i32 n = 0;
        u64 v = (u64)pids[k];
        while (v) { tmp[n++] = (char)('0' + v % 10); v /= 10; }
        while (n > 0) console_putc(tmp[--n]);
    }
    console_puts("\n");

    u64 frame = uproc_enter_first();
    if (!frame) {
        console_puts("[user] no ready process\n");
        return;
    }
    xhg_iretq_frame(frame);
}
#endif /* AUTO stub */
