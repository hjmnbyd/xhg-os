/* XHG Turbo X — native XHG64 system-call dispatcher.
 *
 * Register convention:
 *   rax = call number
 *   rdi = argument 1
 *   rsi = argument 2
 *   rdx = argument 3
 *   r10 = argument 4
 *   r8  = argument 5
 *   r9  = argument 6
 *   rax = result
 *
 * Success returns a non-negative result; failure returns a negative XHG code.
 * This file contains no Linux call-number table and no Linux error translation.
 */
#include "xhg.h"

/* V1.0: set when a ring-3 program calls exit; the int 0x80 stub halts instead
 * of returning to user mode. V1.1: only set when no further user process can
 * be scheduled. */
volatile int user_exited = 0;

/* V1.1: frame pointer to switch to after a user syscall (exit/yield); 0 means
 * return to the same process. Set by xhg_syscall, consumed by isr_80 common. */
u64 xhg_syscall_next_frame = 0;

/* User address range for the V1.0 demo program (0x700000000000-0x700000200000). */
#define USER_BASE 0x700000000000ULL
#define USER_END  0x700000200000ULL

/* V1.2: validate a user buffer [addr, addr+len) lies inside the mapped user
 * region. The demo programs and their buffers all live in this range. */
static int user_range_ok(u64 addr, u64 len)
{
    if (len == 0)
        return 1;
    if (addr < USER_BASE || addr + len > USER_END)
        return 0;
    return 1;
}

static u64 string_length(const char *s)
{
    u64 n = 0;
    while (s[n])
        n++;
    return n;
}

static u64 copy_version(char *dst, u64 cap)
{
    const char *version = XHG_VERSION_STRING;
    u64 len = string_length(version);

    if (!dst)
        return (u64)XHG_EFAULT;
    if (cap == 0)
        return (u64)XHG_ERANGE;
    if (cap <= len)
        return (u64)XHG_ERANGE;

    for (u64 i = 0; i < len; i++)
        dst[i] = version[i];
    dst[len] = '\0';
    return len;
}

u64 xhg_syscall(struct xhg_frame *f, u64 nr, u64 a1, u64 a2, u64 a3, u64 a4, u64 a5, u64 a6)
{
    (void)a3;
    (void)a4;
    (void)a5;
    (void)a6;

    xhg_syscall_next_frame = 0;

    switch (nr) {
    case XHG_SYS_EXIT:
        xhg_exit_code = (i32)a1;
        if (uproc_is_running()) {
            /* V1.1: reap the user process and switch to the next READY one.
             * If none remains, uproc_exit returns 0 and we halt. */
            u64 frame = uproc_exit((i32)a1);
            if (frame) {
                xhg_syscall_next_frame = frame;
                return XHG_OK;
            }
            user_exited = 1;
            return XHG_OK;
        }
        user_exited = 1;
        return XHG_OK;

    case XHG_SYS_WRITE:
        if (!a2)
            return (u64)XHG_EFAULT;
        if (a3 > 65536)
            return (u64)XHG_ERANGE;
        /* V1.0: user pointer must lie inside the mapped user region. */
        if (a2 < USER_BASE || a2 + a3 > USER_END)
            return (u64)XHG_EFAULT;
        return console_write((const char *)a2, a3);

    case XHG_SYS_VERSION:
        return copy_version((char *)a1, a2);

    case XHG_SYS_YIELD:
        if (uproc_is_running()) {
            u64 frame = uproc_yield(f);
            if (frame)
                xhg_syscall_next_frame = frame;
            return XHG_OK;
        }
        return (u64)task_yield();

    case XHG_SYS_TICKS:
        return xhg_ticks;

    case XHG_SYS_WAIT:
        /* V1.10: ring-3 processes block on a channel and switch to the next
         * READY process; kernel tasks keep the task_wait path. V1.11: a2 is
         * the timeout in ticks (0 = infinite). */
        if (uproc_is_running()) {
            u64 frame = uproc_wait(f, a1, a2);
            if (frame)
                xhg_syscall_next_frame = frame;
            return XHG_OK;
        }
        return (u64)task_wait(a1);

    case XHG_SYS_WAKE:
        /* V1.11: a2 = count (0 = wake all, else oldest count in FIFO). */
        if (uproc_is_running())
            return (u64)uproc_wake(a1, a2);
        return (u64)task_wake(a1);

    case XHG_SYS_SEM_INIT:
        /* V1.12: initialize counting semaphore id with initial tokens. */
        return (u64)sem_init((u32)a1, (u32)a2);

    case XHG_SYS_SEM_WAIT:
        /* V1.12: consume a token or block on the semaphore channel. */
        if (uproc_is_running()) {
            u64 frame = sem_wait(f, (u32)a1, a2);
            if (frame)
                xhg_syscall_next_frame = frame;
            return XHG_OK;
        }
        return (u64)XHG_ENOSYS;

    case XHG_SYS_SEM_POST:
        /* V1.12: wake oldest waiter or store a token. */
        if (uproc_is_running())
            return (u64)sem_post((u32)a1);
        return (u64)XHG_ENOSYS;

    case XHG_SYS_SEM_COUNT:
        /* V1.13: query current token count. */
        if (uproc_is_running())
            return (u64)sem_count((u32)a1);
        return (u64)XHG_ENOSYS;

    case XHG_SYS_SEM_DESTROY:
        /* V1.14: destroy semaphore, wake all waiters with XHG_EDESTROY. */
        if (uproc_is_running())
            return (u64)sem_destroy((u32)a1);
        return (u64)XHG_ENOSYS;

    case XHG_SYS_FD_LIMIT:
        /* V1.22: a1==0 queries the current fd cap; otherwise set it and
         * return the old cap. ERANGE/EINVAL come from uproc_set_fd_limit. */
        if (!uproc_is_running())
            return (u64)XHG_ENOSYS;
        if (a1 == 0)
            return (u64)uproc_fd_limit();
        return (u64)uproc_set_fd_limit((u32)a1);

    case XHG_SYS_SEEK:
        /* V1.24: a1=fd, a2=offset, a3=whence (0 SET / 1 CUR / 2 END).
         * Returns the new absolute offset or a negative XHG code. */
        return (u64)vfs_seek((i32)a1, (i64)a2, (u32)a3);

    case XHG_SYS_FDREF:
        /* V1.25: a1=fd; return the file-level open refcount of the backing
         * file (counts all opens across processes), or a negative XHG code. */
        return (u64)vfs_fd_refcount((i32)a1);

    case XHG_SYS_FILES:
        /* V1.26: return the number of distinct backing files currently open. */
        return (u64)vfs_files_used();

    case XHG_SYS_OPEN: {
        /* V1.2: validate the user path pointer byte-by-byte and copy it into
         * a kernel buffer before touching the MFS. */
        if (!user_range_ok(a1, 1))
            return (u64)XHG_EFAULT;
        char path[32];
        u64 i = 0;
        const char *up = (const char *)a1;
        for (; i < sizeof(path) - 1; i++) {
            if (!user_range_ok(a1 + i, 1))
                return (u64)XHG_EFAULT;
            path[i] = up[i];
            if (path[i] == '\0')
                break;
        }
        path[i] = '\0';
        if (i == 0)
            return (u64)XHG_EINVAL;
        return (u64)vfs_open(path, (u32)a2);
    }

    case XHG_SYS_READ: {
        if (!user_range_ok(a2, a3))
            return (u64)XHG_EFAULT;
        return (u64)vfs_read((i32)a1, (void *)a2, a3);
    }

    case XHG_SYS_FWRITE:
        if (!user_range_ok(a2, a3))
            return (u64)XHG_EFAULT;
        return (u64)vfs_write((i32)a1, (const void *)a2, a3);

    case XHG_SYS_CLOSE:
        return (u64)vfs_close((i32)a1);

    case XHG_SYS_UNLINK: {
        /* V1.6: validate the user path byte-by-byte and copy it into a kernel
         * buffer before unlinking, same as OPEN. */
        if (!user_range_ok(a1, 1))
            return (u64)XHG_EFAULT;
        char path[32];
        u64 i = 0;
        const char *up = (const char *)a1;
        for (; i < sizeof(path) - 1; i++) {
            if (!user_range_ok(a1 + i, 1))
                return (u64)XHG_EFAULT;
            path[i] = up[i];
            if (path[i] == '\0')
                break;
        }
        path[i] = '\0';
        if (i == 0)
            return (u64)XHG_EINVAL;
        return (u64)vfs_unlink(path);
    }

    case XHG_SYS_GETPID:
        if (uproc_is_running())
            return (u64)uproc_current_pid();
        return (u64)task_current_pid();

    default:
        return (u64)XHG_ENOSYS;
    }
}

/* V1.0: int 0x80 entry. The stub passes the saved frame; extract the call
 * number and arguments from the frame registers, dispatch, and write the
 * result back into rax for the iretq return. */
u64 xhg_syscall_entry(struct xhg_frame *f)
{
    u64 nr = f->rax;
    /* V1.9: entry switched CR3 to the kernel PML4; attach the current
     * process's user mappings so the handler can dereference user buffers. */
    if (uproc_is_running())
        vm_attach_user_space(uproc_current_pml4());
    u64 ret = xhg_syscall(f, nr, f->rdi, f->rsi, f->rdx, f->r10, f->r8, f->r9);
    f->rax = ret;
    /* V1.1: return the frame to switch to (exit/yield), or 0 to stay. */
    if (xhg_syscall_next_frame == 0) {
        /* V1.8: stay on the current process; restore its user PML4. */
        u64 p = uproc_current_pml4();
        xhg_return_cr3 = p ? p : vm_kernel_pml4_phys();
    }
    return xhg_syscall_next_frame;
}
