/* XHG Turbo X — native 64-bit kernel public definitions.
 * No Linux ABI compatibility layer is provided.
 */
#pragma once

typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned int   u32;
typedef unsigned long  u64;
typedef signed char    i8;
typedef short          i16;
typedef int            i32;
typedef long           i64;

#define XHG_VERSION_MAJOR 1
#define XHG_VERSION_MINOR 26
#define XHG_VERSION_STRING "XHG Turbo X V1.26"

/* Native XHG64 result codes. Negative values are errors. */
typedef enum {
    XHG_OK     = 0,
    XHG_EINVAL = -1,
    XHG_EFAULT = -2,
    XHG_ENOSYS = -3,
    XHG_EPERM  = -4,
    XHG_ERANGE = -5,
    XHG_ENOMEM = -6,
    XHG_ENOENT = -7,
    XHG_EIO    = -8,
    XHG_ETIMEDOUT = -9,
    XHG_EDESTROY = -10,
    XHG_EMFILE = -11
} xhg_err_t;

/* Native XHG64 call numbers. These are not Linux call numbers. */
#define XHG_SYS_EXIT    1
#define XHG_SYS_WRITE   2
#define XHG_SYS_VERSION 3
#define XHG_SYS_YIELD   4
#define XHG_SYS_TICKS   5
#define XHG_SYS_OPEN    6
#define XHG_SYS_READ    7
#define XHG_SYS_CLOSE   8
#define XHG_SYS_GETPID  9
#define XHG_SYS_WAIT    10
#define XHG_SYS_WAKE    11
#define XHG_SYS_FWRITE  12
#define XHG_SYS_UNLINK  13
#define XHG_SYS_SEM_INIT 14
#define XHG_SYS_SEM_WAIT 15
#define XHG_SYS_SEM_POST 16
#define XHG_SYS_SEM_COUNT 17
#define XHG_SYS_SEM_DESTROY 18
#define XHG_SYS_FD_LIMIT 19
#define XHG_SYS_SEEK    20
#define XHG_SYS_FDREF   21
#define XHG_SYS_FILES   22
#define XHG_SYS_NR_MAX  XHG_SYS_FILES

/* SEEK whence values (native XHG64, not Linux). */
#define XHG_SEEK_SET 0
#define XHG_SEEK_CUR 1
#define XHG_SEEK_END 2

/* open() flags (native XHG64, not Linux). */
#define XHG_O_RDONLY  0x00
#define XHG_O_WRONLY  0x01
#define XHG_O_RDWR    0x02
#define XHG_O_CREAT   0x40

#define XHG_HEAP_SIZE   (64 * 1024)
#define XHG_MAX_TASKS   8
#define XHG_MAX_FILES   16
#define XHG_FILE_DATA   4096

/* Page-table entry flags (used by vm.c / elf.c / user.c). */
#define PTE_P   0x001ULL
#define PTE_RW  0x002ULL
#define PTE_US  0x004ULL
#define PTE_PS  0x080ULL
#define PTE_XD  0x8000000000000000ULL

/* console.c */
void console_init(void);
void console_putc(char c);
void console_puts(const char *s);
u64  console_write(const char *s, u64 len);

/* string.c */
u64  xhg_strlen(const char *s);
i32  xhg_strcmp(const char *a, const char *b);
char *xhg_strncpy(char *dst, const char *src, u64 cap);
void *xhg_memcpy(void *dst, const void *src, u64 len);

/* cpu/gdt.c */
void gdt_init(void);

/* timer.c: PIT channel 0 at ~100 Hz, IRQ0 tick. */
void timer_init(void);
void timer_tick(void);

/* cpu/idt.c and isr.S */
/* Stack layout low -> high after the stub pushes rax..r15, vector, error,
 * then the CPU's rip/cs/rflags/rsp/ss. Must match the push order in isr.S. */
struct xhg_frame {
    u64 rax, rbx, rcx, rdx, rdi, rsi, rbp, r8, r9, r10, r11, r12, r13, r14, r15;
    u64 vector, error;
    u64 rip, cs, rflags, rsp, ss;
};
void idt_init(void);
void idt_set_gate(u32 vector, void *handler, u8 dpl);
/* V1.4: returns the next user process frame to switch to (0 = halt/stay). */
u64 xhg_exception_handler(struct xhg_frame *frame);

/* mm.c */
void mm_init(void);
void *kmalloc(u64 size);
void kfree(void *p);
u64  kmalloc_used(void);

/* vm.c */
void vm_init(void);
i32  vm_map_region(u64 virt, u64 phys, u64 pages, u32 flags);
i32  vm_map_user(u64 virt, u64 phys, u64 pages, u64 flags);
u64  vm_alloc_phys(u64 pages);
u64  vm_get_cr3(void);
void vm_print_status(void);
/* V1.1: per-process user address spaces. */
u64  vm_create_user_space(void);
i32  vm_map_user_in(u64 pml4_phys, u64 virt, u64 phys, u64 pages, u64 flags);
/* V1.8: kernel PML4 physical address, used as the restore target for the
 * kernel-task path when a tick fires outside a user process. */
u64  vm_kernel_pml4_phys(void);
/* V1.9: copy a user process's high-half PML4 entries into the kernel PML4 so
 * the handler running in kernel PML4 can dereference user buffers. */
void vm_attach_user_space(u64 user_pml4_phys);

/* V1.8: trap-entry CR3 restore target (set by the C handler, consumed by the
 * stub epilogue and xhg_iretq_frame). */
extern u64 xhg_return_cr3;

/* uproc.c: current process PML4 for the stay-path CR3 restore. */
u64  uproc_current_pml4(void);

/* proc.c */
struct xhg_frame;
enum xhg_task_state {
    XHG_TASK_IDLE = 0,
    XHG_TASK_READY,
    XHG_TASK_RUNNING,
    XHG_TASK_BLOCKED,
    XHG_TASK_EXITED
};

struct xhg_task {
    u32  pid;
    char name[16];
    u64  rsp;          /* saved kernel stack pointer for context switch */
    u64  stack_base;   /* allocated kernel stack bottom */
    void (*entry)(void); /* task entry function */
    i32  state;
    u64  wait_channel; /* blocked wait channel, 0 = not waiting */
    i32  exit_code;
    u32  quantum;      /* remaining ticks before preemption */
};

void tasks_init(void);
i32  task_current_pid(void);
u32  task_yield(void);
i32  task_create(const char *name, void (*entry)(void));
void task_exit(i32 code);
i32  task_wait(u64 channel);
i32  task_wake(u64 channel);
void task_list(void);

/* Preemptive tick path: called from IRQ0 common with the saved frame.
 * Returns the next task's frame pointer to switch to, or 0 to stay. */
u64  task_preempt(struct xhg_frame *frame);
u64  irq_tick_handler(struct xhg_frame *frame);
/* V1.3: kernel preempt regression counters and task lookup. */
u64  task_preempt_count(void);
i32  task_state_by_pid(i32 pid);
i32  task_exit_code_by_pid(i32 pid);

/* switch.S: save a full interrupt frame, swap stack, restore with iretq.
 * void xhg_switch_full(u64 *old_rsp, u64 new_rsp); */
void xhg_switch_full(u64 *old_rsp, u64 new_rsp);

/* mfs.c / vfs.c */
#define VFS_MAX_FD 16
/* V1.23: system-wide cap on live fds across all processes (and the kernel
 * fallback table). A process may still be under its own per-process cap, but
 * once the global budget is exhausted every open returns EMFILE. */
#define VFS_GLOBAL_FD_MAX 20
/* V1.26: system-wide cap on distinct backing files (ref-table entries), not
 * fd slots. Reopening an already-open file does not consume a new file slot;
 * the budget defaults to the ref-table ceiling and is lowered by the AUTO
 * test harness. */
#define VFS_GLOBAL_FILE_MAX 32

/* V1.20: per-process fd entry. Each user process owns its own table; fd
 * numbers are local to the process, so two processes may both use fd 1. */
struct vfs_fd {
    int used;
    int disk;   /* 1 = disk MFS (dmfs), 0 = in-memory MFS */
    i32 idx;    /* index into the backing MFS */
    u32 pos;    /* V1.24: per-open file offset; independent for each open */
};

/* V1.25: file-level open reference count. Multiple opens of the same backing
 * file (same disk+idx) share one ref entry; each open increments, each close
 * decrements. This distinguishes "same file opened N times" from "N distinct
 * files" for future quota accounting. */
#define VFS_REF_MAX 32
struct vfs_ref {
    int used;
    int disk;
    i32 idx;
    u32 refs;
};

i32  vfs_open(const char *path, u32 flags);
i32  vfs_read(i32 fd, void *buf, u64 len);
i32  vfs_write(i32 fd, const void *buf, u64 len);
i32  vfs_seek(i32 fd, i64 off, u32 whence);
i32  vfs_close(i32 fd);
i32  vfs_unlink(const char *path);
void vfs_list(void);
/* V1.25: refcount accounting. vfs_ref_inc/dec are called from alloc/close;
 * vfs_ref_release_table releases all refs held by a process table on exit;
 * vfs_fd_refcount returns the backing file's refcount for a live fd. */
i32  vfs_ref_inc(int disk, i32 idx);
i32  vfs_ref_dec(int disk, i32 idx);
u32  vfs_ref_count(int disk, i32 idx);
void vfs_ref_release_table(struct vfs_fd *tab);
i32  vfs_fd_refcount(i32 fd);
i32  vfs_ref_verify(void);
i32  vfs_ref_all_free(void);
/* V1.26: distinct-file budget. vfs_global_files_used counts live ref entries;
 * vfs_set_file_budget lowers the ceiling (test harness); vfs_files_used is
 * the XHG_SYS_FILES syscall handler. */
u32  vfs_global_files_used(void);
void vfs_set_file_budget(u32 n);
u32  vfs_files_used(void);
/* V1.19: fd table consistency and leak checks. V1.20: iterate all per-process
 * tables (and the kernel fallback table). */
i32  vfs_verify(void);
i32  vfs_all_free(void);
i32  mfs_unlink(const char *path);

/* ata.c — V1.5 ATA PIO driver (LBA28, master on a given base). */
i32  ata_probe(u16 base);
i32  ata_read_sectors(u32 lba, u32 count, void *buf);
i32  ata_write_sectors(u32 lba, u32 count, const void *buf);

/* dmfs.c — V1.5 disk-backed MFS (superblock + directory + bitmap + data).
 * V1.6: free-sector bitmap, unlink and space reclamation. */
i32  dmfs_mount(void);
i32  dmfs_format(void);
i32  dmfs_create(const char *name);
i32  dmfs_write(i32 idx, const void *buf, u64 len);
i32  dmfs_read(i32 idx, void *buf, u64 len);
/* V1.24: byte-offset read/write for per-fd position; write_at does a
 * read-modify-write of the whole file so partial writes preserve neighbors. */
i32  dmfs_read_at(i32 idx, void *buf, u64 len, u64 off);
i32  dmfs_write_at(i32 idx, const void *buf, u64 len, u64 off);
i32  dmfs_lookup(const char *name);
i32  dmfs_unlink(i32 idx);
i32  dmfs_is_mounted(void);
u32  dmfs_entry_start(i32 idx);
u32  dmfs_entry_size(i32 idx);
i32  dmfs_verify(void);
/* V1.16: compact used files to a contiguous prefix, rebuild bitmap. */
i32  dmfs_defrag(void);
void dmfs_list(void);

/* shell.c — V1.5 disk MFS auto-test harnesses (only compiled with flags). */
void shell_disk_test(void);
void shell_disk_verify(void);
/* V1.7: user-program disk persistence harnesses (only compiled with flags). */
void shell_disk_user_test(void);
void shell_disk_user_verify(void);
/* V1.6: disk unlink persistence verify (only compiled with flags). */
void shell_disk_unlink_verify(void);
/* V1.15: multi-file coexistence, bitmap accounting and delete/reuse. */
void shell_disk_multi_test(void);
/* V1.16: defrag compaction and tail free-space coalescing. */
void shell_disk_defrag_test(void);
/* V1.18: multi-process concurrent disk write + MFS lock harnesses. */
void shell_disk_concurrent_test(void);
void shell_disk_concurrent_verify(void);
/* V1.19: global fd table lock + concurrent open/close stress harnesses. */
void shell_fd_lock_test(void);
void shell_fd_lock_verify(void);
/* V1.20: per-process fd table isolation harnesses. */
void shell_fd_perproc_test(void);
void shell_fd_perproc_verify(void);
/* V1.21: per-process fd quota (EMFILE) + fd-number reuse harnesses. */
void shell_fd_quota_test(void);
void shell_fd_quota_verify(void);
/* V1.22: configurable per-process fd limit (set_fd_limit) harnesses. */
void shell_fd_limit_test(void);
void shell_fd_limit_verify(void);
/* V1.23: system-wide fd budget (global cap) harnesses. */
void shell_fd_global_test(void);
void shell_fd_global_verify(void);
/* V1.24: per-fd independent file offset (seek/read/write position) harnesses. */
void shell_fd_seek_test(void);
void shell_fd_seek_verify(void);
/* V1.25: same-file multi-open refcount harnesses. */
void shell_fd_ref_test(void);
void shell_fd_ref_verify(void);
/* V1.26: distinct-file global budget harnesses. */
void shell_fd_files_test(void);
void shell_fd_files_verify(void);

/* elf.c */
u64  elf_load(const void *image, u64 size);
u64  elf_load_user(const void *image, u64 size);
u64  elf_load_user_in(u64 pml4_phys, const void *image, u64 size);

/* user.c */
void user_launch(void);
void user_exit_halt(void);

/* uproc.c — V1.1 ring-3 multi-tasking */
void uproc_init(void);
i32  uproc_create(const char *name, const void *image, u64 size);
u64  uproc_enter_first(void);   /* pick first READY, switch CR3, return frame ptr */
u64  uproc_preempt(struct xhg_frame *frame);
u64  uproc_exit(i32 code);
u64  uproc_yield(struct xhg_frame *frame);
/* V1.10: ring-3 channel blocking/wakeup. V1.11: timeout + FIFO wake-one.
 * wait: timeout ticks (0 = infinite); wake: count=0 wakes all, else oldest
 * count waiters in FIFO order. */
u64  uproc_wait(struct xhg_frame *frame, u64 channel, u64 timeout);
i32  uproc_wake(u64 channel, u64 count);
/* V1.14: wake waiters with a custom resume code (used by SEM_DESTROY). */
i32  uproc_wake_code(u64 channel, u64 count, i64 code);
/* V1.11: expire timed-out blocked waiters on every tick. */
void uproc_tick(void);
i32  uproc_current_pid(void);
i32  uproc_is_running(void);
void uproc_list(void);
/* V1.4: per-process exit code lookup and full code dump for the fault test. */
i32  uproc_exit_code_by_pid(i32 pid);
void uproc_dump_codes(void);
/* V1.20: current process's per-process fd table (NULL in kernel context). */
struct vfs_fd *uproc_fd_table(void);
/* V1.20: verify every process's fd table and check all tables are empty. */
i32  uproc_fd_verify_all(void);
i32  uproc_fd_all_free(void);
/* V1.22: per-process fd cap. uproc_set_fd_limit returns the old limit on
 * success, ERANGE if lim > VFS_MAX_FD, EINVAL if lim < currently open fds.
 * uproc_fd_limit returns the current cap (VFS_MAX_FD in kernel context). */
i32  uproc_set_fd_limit(u32 lim);
u32  uproc_fd_limit(void);
u32  uproc_fd_used(void);
/* V1.23: total live fds across every process's table (system-wide budget). */
u32  uproc_fd_global_used(void);

/* sem.c — V1.12 counting semaphores.
 * SEM_INIT(id, initial) sets the token count; SEM_WAIT(id, timeout) consumes
 * a token or blocks on the semaphore channel (timeout ticks, 0 = infinite);
 * SEM_POST(id) wakes the oldest waiter or stores a token when none waits. */
i32  sem_init(u32 id, u32 initial);
i32  sem_post(u32 id);
u64  sem_wait(struct xhg_frame *frame, u32 id, u64 timeout);
/* V1.13: return the current token count of semaphore id (0 if uninitialized). */
i32  sem_count(u32 id);
/* V1.14: destroy semaphore id, wake all waiters with XHG_EDESTROY and reset. */
i32  sem_destroy(u32 id);

/* switch.S: load a saved frame and iretq (used to enter the first user task). */
void xhg_iretq_frame(u64 frame_ptr);

/* shell.c */
void shell_run_line(const char *line);
/* V1.3: auto-test harness, only compiled with -DXHG_AUTO_TEST. */
void shell_auto_test(void);
/* V1.4: ring-3 fault isolation test, only compiled with -DXHG_AUTO_FAULT. */
void shell_fault_test(void);
/* V1.10: ring-3 wait/wake test, only compiled with -DXHG_AUTO_WAIT. */
void shell_wait_test(void);
/* V1.11: FIFO wake-one + timeout regression, only compiled with -DXHG_AUTO_WAIT2. */
void shell_wait2_test(void);
/* V1.12: counting semaphore regression, only compiled with -DXHG_AUTO_SEM. */
void shell_sem_test(void);
/* V1.13: multi-token concurrency, timeout retry and token cap regression. */
void shell_sem2_test(void);
/* V1.14: SEM_DESTROY wake + multi-round timeout retry regression. */
void shell_sem3_test(void);
/* V1.17: destroy-vs-timeout boundary + destroy/reinit race regression. */
void shell_sem4_test(void);

/* syscall.c */
u64 xhg_syscall(struct xhg_frame *f, u64 nr, u64 a1, u64 a2, u64 a3, u64 a4, u64 a5, u64 a6);
u64 xhg_syscall_entry(struct xhg_frame *f);
extern volatile int user_exited;
extern u64 xhg_syscall_next_frame;

/* main.c */
extern volatile u64 xhg_ticks;
extern i32          xhg_exit_code;
void kmain(void);
