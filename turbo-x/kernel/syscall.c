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
 * of returning to user mode. */
volatile int user_exited = 0;

/* User address range for the V1.0 demo program (0x700000000000-0x700000200000). */
#define USER_BASE 0x700000000000ULL
#define USER_END  0x700000200000ULL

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

u64 xhg_syscall(u64 nr, u64 a1, u64 a2, u64 a3, u64 a4, u64 a5, u64 a6)
{
    (void)a3;
    (void)a4;
    (void)a5;
    (void)a6;

    switch (nr) {
    case XHG_SYS_EXIT:
        xhg_exit_code = (i32)a1;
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
        return (u64)task_yield();

    case XHG_SYS_TICKS:
        return xhg_ticks;

    case XHG_SYS_WAIT:
        return (u64)task_wait(a1);

    case XHG_SYS_WAKE:
        return (u64)task_wake(a1);

    case XHG_SYS_OPEN:
        return (u64)vfs_open((const char *)a1, (u32)a2);

    case XHG_SYS_READ:
        return (u64)vfs_read((i32)a1, (void *)a2, a3);

    case XHG_SYS_CLOSE:
        return (u64)vfs_close((i32)a1);

    case XHG_SYS_GETPID:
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
    u64 ret = xhg_syscall(nr, f->rdi, f->rsi, f->rdx, f->r10, f->r8, f->r9);
    f->rax = ret;
    return ret;
}
