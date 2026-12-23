/* XHG Turbo X V1.1 — ring-3 multi-tasking.
 *
 * Each user process owns its own PML4 (address space), user stack and a saved
 * ring-3 interrupt frame. The PIT tick preempts the running user process,
 * saves its frame, picks the next READY process, switches CR3 and returns the
 * next frame pointer for the IRQ epilogue to iretq into. Syscall exit/yield
 * use the same switch path.
 *
 * Frame layout (matches struct xhg_frame):
 *   [0..14] rax,rbx,rcx,rdx,rdi,rsi,rbp,r8,r9,r10,r11,r12,r13,r14,r15
 *   [15] vector, [16] error, [17] rip, [18] cs, [19] rflags, [20] rsp, [21] ss
 */
#include "xhg.h"

#define UPROC_MAX        8
#define UPROC_STACK_PAGES 1
#define UPROC_STACK_VADDR 0x700000100000ULL
#define UPROC_QUANTUM    10

/* State values. */
#define UPROC_FREE    0
#define UPROC_READY   1
#define UPROC_RUNNING 2
#define UPROC_EXITED  3
#define UPROC_BLOCKED 4   /* V1.10: waiting on a channel */

struct uproc {
    u32  pid;
    char name[16];
    u64  pml4;
    u64  stack_phys;
    u64  stack_vaddr;
    u64  frame[22];
    u32  state;
    u32  quantum;
    i32  exit_code;
    u64  wait_channel; /* V1.10: blocked wait channel, 0 = not waiting */
    u64  wait_seq;     /* V1.11: FIFO arrival order on the channel */
    u64  wait_deadline; /* V1.11: xhg_ticks deadline; 0 = infinite */
    /* V1.20: per-process fd table. fd numbers are local to this process;
     * two processes may both use fd 1 without colliding. */
    struct vfs_fd fds[VFS_MAX_FD];
    /* V1.22: configurable per-process fd cap; defaults to VFS_MAX_FD. */
    u32 fd_limit;
};

static struct uproc up[UPROC_MAX];
static i32 up_current = -1;
static u32 up_next_pid = 1;
/* V1.11: monotonic FIFO sequence for waiters. */
static u64 up_wait_seq = 0;

/* V1.8: CR3 to restore before iretq. The trap path stays in the current user
 * PML4; the C handler records the target PML4 here and the stub restores it
 * after popping the frame. Set by uproc_preempt/exit/yield and the syscall/
 * exception entry wrappers. */
u64 xhg_return_cr3 = 0;

/* V1.8: current running process's PML4 (for the stub CR3 restore on stay). */
u64 uproc_current_pml4(void)
{
    if (up_current < 0)
        return 0;
    return up[up_current].pml4;
}

void uproc_init(void)
{
    for (u32 i = 0; i < UPROC_MAX; i++) {
        up[i].pid = 0;
        up[i].pml4 = 0;
        up[i].stack_phys = 0;
        up[i].stack_vaddr = 0;
        up[i].state = UPROC_FREE;
        up[i].quantum = 0;
        up[i].exit_code = 0;
        up[i].wait_channel = 0;
        up[i].wait_seq = 0;
        up[i].wait_deadline = 0;
        xhg_strncpy(up[i].name, "uproc", sizeof(up[i].name));
        for (u32 r = 0; r < 22; r++)
            up[i].frame[r] = 0;
        for (u32 f = 0; f < VFS_MAX_FD; f++) {
            up[i].fds[f].used = 0;
            up[i].fds[f].disk = 0;
            up[i].fds[f].idx = 0;
        }
        up[i].fd_limit = VFS_MAX_FD;
    }
    up_current = -1;
    up_next_pid = 1;
}

/* Round-robin pick the next READY process starting after up_current.
 * Returns index, or -1 if none. */
static i32 uproc_pick_next(void)
{
    for (u32 k = 1; k <= UPROC_MAX; k++) {
        i32 idx = (up_current + k) % UPROC_MAX;
        if (up[idx].state == UPROC_READY)
            return idx;
    }
    return -1;
}

i32 uproc_create(const char *name, const void *image, u64 size)
{
    for (u32 i = 0; i < UPROC_MAX; i++) {
        if (up[i].state != UPROC_FREE)
            continue;

        u64 pml4 = vm_create_user_space();
        if (!pml4)
            return XHG_ENOMEM;

        u64 entry = elf_load_user_in(pml4, image, size);
        if (entry == 0 || entry > 0x00007FFFFFFFFFFFULL) {
            console_puts("[uproc] elf entry bad: ");
            console_puts(name);
            console_puts("\n");
            return XHG_EFAULT;
        }

        u64 sp = vm_alloc_phys(UPROC_STACK_PAGES);
        if (!sp)
            return XHG_ENOMEM;
        if (vm_map_user_in(pml4, UPROC_STACK_VADDR, sp, UPROC_STACK_PAGES,
                           PTE_RW | PTE_XD) != XHG_OK)
            return XHG_ENOMEM;

        up[i].pid = up_next_pid++;
        xhg_strncpy(up[i].name, name, sizeof(up[i].name));
        up[i].pml4 = pml4;
        up[i].stack_phys = sp;
        up[i].stack_vaddr = UPROC_STACK_VADDR;
        up[i].state = UPROC_READY;
        up[i].quantum = UPROC_QUANTUM;
        up[i].exit_code = 0;
        up[i].wait_channel = 0;
        up[i].wait_seq = 0;
        up[i].wait_deadline = 0;
        for (u32 f = 0; f < VFS_MAX_FD; f++) {
            up[i].fds[f].used = 0;
            up[i].fds[f].disk = 0;
            up[i].fds[f].idx = 0;
        }
        up[i].fd_limit = VFS_MAX_FD;

        /* Build the initial ring-3 frame. */
        u64 *f = up[i].frame;
        for (u32 r = 0; r < 15; r++)
            f[r] = 0;
        f[15] = 0;                       /* vector */
        f[16] = 0;                       /* error */
        f[17] = entry;                   /* rip */
        f[18] = 0x1B;                    /* cs = user code (RPL3) */
        f[19] = 0x202;                   /* rflags: IF set */
        f[20] = UPROC_STACK_VADDR + 4096;/* rsp */
        f[21] = 0x23;                    /* ss = user data (RPL3) */
        return (i32)up[i].pid;
    }
    return XHG_ERANGE;
}

/* Pick the first READY process, mark running, return its frame. V1.8: do NOT
 * switch CR3 here; xhg_iretq_frame pops the frame in the kernel PML4 and restores
 * CR3 to the target user PML4 before iretq. Returns 0 if none. */
u64 uproc_enter_first(void)
{
    i32 next = uproc_pick_next();
    if (next < 0)
        return 0;
    up_current = next;
    up[next].state = UPROC_RUNNING;
    up[next].quantum = UPROC_QUANTUM;
    xhg_return_cr3 = up[next].pml4;
    return (u64)up[next].frame;
}

/* Save the current user frame, pick the next READY process, switch CR3 and
 * return its frame pointer for the IRQ epilogue. Returns 0 to stay. */
u64 uproc_preempt(struct xhg_frame *frame)
{
    if (up_current < 0 || up[up_current].state != UPROC_RUNNING)
        return 0;

    if (up[up_current].quantum > 0) {
        up[up_current].quantum--;
        xhg_return_cr3 = up[up_current].pml4;
        return 0;
    }

    /* Quantum expired: save the IRQ frame into the process buffer. */
    for (u32 r = 0; r < 22; r++)
        up[up_current].frame[r] = ((u64 *)frame)[r];
    up[up_current].state = UPROC_READY;

    i32 next = uproc_pick_next();
    if (next < 0) {
        up[up_current].state = UPROC_RUNNING;
        up[up_current].quantum = UPROC_QUANTUM;
        xhg_return_cr3 = up[up_current].pml4;
        return 0;
    }

    up_current = next;
    up[next].state = UPROC_RUNNING;
    up[next].quantum = UPROC_QUANTUM;
    xhg_return_cr3 = up[next].pml4;
    return (u64)up[next].frame;
}

/* Mark the current user process exited, pick the next READY, switch CR3 and
 * return its frame pointer. Returns 0 when no process remains. */
u64 uproc_exit(i32 code)
{
    if (up_current < 0)
        return 0;
    up[up_current].exit_code = code;
    up[up_current].state = UPROC_EXITED;
    /* V1.20: close all fds owned by the exiting process; backing files stay on
     * disk, only the per-process table is cleared. V1.25: release the file-level
     * refs held by this table before clearing, so the ref table stays balanced. */
    vfs_ref_release_table(up[up_current].fds);
    for (u32 f = 0; f < VFS_MAX_FD; f++) {
        up[up_current].fds[f].used = 0;
        up[up_current].fds[f].disk = 0;
        up[up_current].fds[f].idx = 0;
    }

    i32 next = uproc_pick_next();
    if (next < 0) {
        up_current = -1;
        return 0;
    }
    up_current = next;
    up[next].state = UPROC_RUNNING;
    up[next].quantum = UPROC_QUANTUM;
    xhg_return_cr3 = up[next].pml4;
    return (u64)up[next].frame;
}

/* Cooperative yield: save the current frame, put it back to READY and switch
 * to the next. Returns the next process's frame pointer, or 0 to stay. */
u64 uproc_yield(struct xhg_frame *frame)
{
    if (up_current < 0)
        return 0;

    /* Save the current syscall frame so we can resume it later. */
    for (u32 r = 0; r < 22; r++)
        up[up_current].frame[r] = ((u64 *)frame)[r];
    up[up_current].state = UPROC_READY;

    i32 next = uproc_pick_next();
    if (next < 0) {
        up[up_current].state = UPROC_RUNNING;
        return 0;
    }
    up_current = next;
    up[next].state = UPROC_RUNNING;
    up[next].quantum = UPROC_QUANTUM;
    xhg_return_cr3 = up[next].pml4;
    return (u64)up[next].frame;
}

/* V1.10: block the current user process on channel, save its syscall frame
 * and switch to the next READY process. V1.11: timeout ticks (0 = infinite)
 * and FIFO arrival sequence. Returns the next frame pointer, or 0 if no READY
 * process exists (caller stays on the current process). */
u64 uproc_wait(struct xhg_frame *frame, u64 channel, u64 timeout)
{
    if (up_current < 0)
        return 0;

    /* Save the current syscall frame so the waiter resumes after WAIT. */
    for (u32 r = 0; r < 22; r++)
        up[up_current].frame[r] = ((u64 *)frame)[r];
    up[up_current].state = UPROC_BLOCKED;
    up[up_current].wait_channel = channel;
    up[up_current].wait_seq = ++up_wait_seq;
    up[up_current].wait_deadline = timeout ? xhg_ticks + timeout : 0;

    i32 next = uproc_pick_next();
    if (next < 0) {
        /* No runnable process: undo the block and stay (test always has a
         * waker; this avoids a deadlock halt in the fallback path). */
        up[up_current].state = UPROC_RUNNING;
        up[up_current].wait_channel = 0;
        up[up_current].wait_seq = 0;
        up[up_current].wait_deadline = 0;
        xhg_return_cr3 = up[up_current].pml4;
        return 0;
    }
    up_current = next;
    up[next].state = UPROC_RUNNING;
    up[next].quantum = UPROC_QUANTUM;
    xhg_return_cr3 = up[next].pml4;
    return (u64)up[next].frame;
}

/* V1.10: wake BLOCKED processes waiting on channel. V1.11: count=0 wakes all;
 * count>0 wakes the oldest count waiters in FIFO arrival order. Each woken
 * waiter's saved frame gets rax=0 (success). Returns number woken. */
i32 uproc_wake(u64 channel, u64 count)
{
    return uproc_wake_code(channel, count, 0);
}

/* V1.14: same FIFO wake, but resume each waiter with a custom rax code
 * (used by SEM_DESTROY to report XHG_EDESTROY instead of success). */
i32 uproc_wake_code(u64 channel, u64 count, i64 code)
{
    /* Collect matching waiters, then wake in FIFO order by wait_seq. */
    i32 idx[UPROC_MAX];
    i32 n = 0;
    for (u32 i = 0; i < UPROC_MAX; i++) {
        if (up[i].state == UPROC_BLOCKED && up[i].wait_channel == channel)
            idx[n++] = (i32)i;
    }
    /* Simple insertion sort by wait_seq (UPROC_MAX is tiny). */
    for (i32 a = 1; a < n; a++) {
        i32 key = idx[a];
        i32 b = a - 1;
        while (b >= 0 && up[idx[b]].wait_seq > up[key].wait_seq) {
            idx[b + 1] = idx[b];
            b--;
        }
        idx[b + 1] = key;
    }
    i32 woken = 0;
    for (i32 k = 0; k < n; k++) {
        if (count != 0 && (u64)woken >= count)
            break;
        i32 i = idx[k];
        up[i].state = UPROC_READY;
        up[i].wait_channel = 0;
        up[i].wait_seq = 0;
        up[i].wait_deadline = 0;
        up[i].frame[0] = (u64)code; /* rax = resume code */
        woken++;
    }
    return woken;
}

/* V1.11: expire timed-out blocked waiters on every tick. Expired waiters
 * become READY with rax = XHG_ETIMEDOUT in their saved frame; the scheduler
 * picks them up on the next switch. */
void uproc_tick(void)
{
    for (u32 i = 0; i < UPROC_MAX; i++) {
        if (up[i].state != UPROC_BLOCKED || up[i].wait_deadline == 0)
            continue;
        if (xhg_ticks >= up[i].wait_deadline) {
            up[i].state = UPROC_READY;
            up[i].wait_channel = 0;
            up[i].wait_seq = 0;
            up[i].wait_deadline = 0;
            up[i].frame[0] = (u64)XHG_ETIMEDOUT;
        }
    }
}

i32 uproc_current_pid(void)
{
    if (up_current < 0)
        return 0;
    return (i32)up[up_current].pid;
}

/* V1.20: current process's per-process fd table, or NULL in kernel context. */
struct vfs_fd *uproc_fd_table(void)
{
    if (up_current < 0)
        return 0;
    return up[up_current].fds;
}

/* V1.20: validate every process's fd table: used slots carry a legal backing
 * and no two slots in the same table share the same backing. */
i32 uproc_fd_verify_all(void)
{
    for (u32 i = 0; i < UPROC_MAX; i++) {
        for (u32 f = 0; f < VFS_MAX_FD; f++) {
            struct vfs_fd *e = &up[i].fds[f];
            if (!e->used)
                continue;
            if (e->disk != 0 && e->disk != 1)
                return XHG_EIO;
            if (e->idx < 0)
                return XHG_EIO;
            for (u32 g = f + 1; g < VFS_MAX_FD; g++) {
                if (up[i].fds[g].used &&
                    up[i].fds[g].disk == e->disk &&
                    up[i].fds[g].idx == e->idx)
                    return XHG_EIO;
            }
        }
    }
    return XHG_OK;
}

/* V1.20: every process's fd table is empty (no leaked fd after exit). */
i32 uproc_fd_all_free(void)
{
    for (u32 i = 0; i < UPROC_MAX; i++) {
        for (u32 f = 0; f < VFS_MAX_FD; f++) {
            if (up[i].fds[f].used)
                return XHG_EIO;
        }
    }
    return XHG_OK;
}

/* V1.22: count currently open fds in the current process's table. */
u32 uproc_fd_used(void)
{
    if (up_current < 0)
        return 0;
    u32 n = 0;
    for (u32 f = 0; f < VFS_MAX_FD; f++) {
        if (up[up_current].fds[f].used)
            n++;
    }
    return n;
}

/* V1.22: current process's fd cap; kernel context falls back to VFS_MAX_FD. */
u32 uproc_fd_limit(void)
{
    if (up_current < 0)
        return VFS_MAX_FD;
    return up[up_current].fd_limit;
}

/* V1.23: count live fds across every process's table (system-wide budget). */
u32 uproc_fd_global_used(void)
{
    u32 n = 0;
    for (u32 i = 0; i < UPROC_MAX; i++) {
        for (u32 f = 0; f < VFS_MAX_FD; f++) {
            if (up[i].fds[f].used)
                n++;
        }
    }
    return n;
}

/* V1.22: set the current process's fd cap. Returns the old cap on success;
 * ERANGE if lim exceeds the table size, EINVAL if lim is below the number of
 * fds already open (cannot lower the cap under live fds). */
i32 uproc_set_fd_limit(u32 lim)
{
    if (up_current < 0)
        return XHG_ENOSYS;
    if (lim > VFS_MAX_FD)
        return XHG_ERANGE;
    u32 used = uproc_fd_used();
    if (lim < used)
        return XHG_EINVAL;
    u32 old = up[up_current].fd_limit;
    up[up_current].fd_limit = lim;
    return (i32)old;
}

i32 uproc_is_running(void)
{
    return (up_current >= 0 && up[up_current].state == UPROC_RUNNING) ? 1 : 0;
}

/* Forward declaration: state name helper defined below. */
static const char *uproc_state_name(u32 s);

/* V1.4: look up a process's exit code by pid (fault test verification). */
i32 uproc_exit_code_by_pid(i32 pid)
{
    for (u32 i = 0; i < UPROC_MAX; i++) {
        if ((i32)up[i].pid == pid)
            return up[i].exit_code;
    }
    return -1;
}

/* V1.4: dump every non-free process's pid/name/state/exit code. Called from
 * user_exit_halt so the fault auto-test can read the killed process's code. */
void uproc_dump_codes(void)
{
    for (u32 i = 0; i < UPROC_MAX; i++) {
        if (up[i].state == UPROC_FREE)
            continue;
        console_puts("[uproc] pid=");
        char tmp[12];
        i32 n = 0;
        u64 v = (u64)up[i].pid;
        while (v) { tmp[n++] = (char)('0' + v % 10); v /= 10; }
        while (n > 0) console_putc(tmp[--n]);
        console_puts(" name=");
        console_puts(up[i].name);
        console_puts(" state=");
        console_puts(uproc_state_name(up[i].state));
        console_puts(" exit=");
        i32 code = up[i].exit_code;
        if (code < 0) {
            console_putc('-');
            code = -code;
        }
        n = 0;
        v = (u64)code;
        if (v == 0) {
            console_putc('0');
        } else {
            while (v) { tmp[n++] = (char)('0' + v % 10); v /= 10; }
            while (n > 0) console_putc(tmp[--n]);
        }
        console_puts("\n");
    }
}

static const char *uproc_state_name(u32 s)
{
    switch (s) {
    case UPROC_READY:   return "ready";
    case UPROC_RUNNING: return "running";
    case UPROC_BLOCKED: return "blocked";
    case UPROC_EXITED:  return "exited";
    default:            return "free";
    }
}

void uproc_list(void)
{
    for (u32 i = 0; i < UPROC_MAX; i++) {
        if (up[i].state == UPROC_FREE)
            continue;
        console_puts("pid=");
        char tmp[12];
        u64 v = up[i].pid;
        i32 n = 0;
        while (v) {
            tmp[n++] = (char)('0' + v % 10);
            v /= 10;
        }
        while (n > 0)
            console_putc(tmp[--n]);
        console_puts(" name=");
        console_puts(up[i].name);
        console_puts(" state=");
        console_puts(uproc_state_name(up[i].state));
        console_puts(" quantum=");
        v = up[i].quantum;
        n = 0;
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
    }
}
