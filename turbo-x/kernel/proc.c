/* Process table, round-robin scheduler and context switch.
 *
 * V0.6: real stack switch for cooperative yield/block/exit.
 * V0.8: unified full-frame context (xhg_switch_full) and tick-driven
 *       preemption. The PIT IRQ0 handler calls irq_tick_handler, which
 *       decrements the current task's quantum and switches when it expires.
 *
 * Both cooperative and preemptive switches save the same interrupt frame
 * layout (r15..rax, vector, error, rip, rflags, cs, ss), so an IRQ epilogue
 * can resume a task saved by either path.
 */
#include "xhg.h"

#define TASK_STACK_SIZE 4096
#define XHG_QUANTUM     10   /* ticks per slice at ~100 Hz = ~100 ms */

static struct xhg_task tasks[XHG_MAX_TASKS];
static i32 current;

/* V1.3: number of real kernel-task preempt switches (quantum expiry in
 * task_preempt). Used by the spin regression auto-test to prove the tick
 * actually switched a CPU-bound kernel task. */
static u64 task_preempt_switches = 0;

u64 task_preempt_count(void)
{
    return task_preempt_switches;
}

i32 task_state_by_pid(i32 pid)
{
    for (u32 i = 0; i < XHG_MAX_TASKS; i++)
        if ((i32)tasks[i].pid == pid)
            return tasks[i].state;
    return -1;
}

i32 task_exit_code_by_pid(i32 pid)
{
    for (u32 i = 0; i < XHG_MAX_TASKS; i++)
        if ((i32)tasks[i].pid == pid)
            return tasks[i].exit_code;
    return -1;
}

/* The first time a new task is switched in, it returns here. The entry
 * function runs, then the task exits with its own return code. */
static void task_trampoline(void)
{
    struct xhg_task *t = &tasks[current];
    t->entry();
    task_exit(0);
}

void tasks_init(void)
{
    for (u32 i = 0; i < XHG_MAX_TASKS; i++) {
        tasks[i].pid = i + 1;
        tasks[i].entry = 0;
        tasks[i].rsp = 0;
        tasks[i].stack_base = 0;
        tasks[i].state = XHG_TASK_EXITED;
        tasks[i].wait_channel = 0;
        tasks[i].exit_code = 0;
        tasks[i].quantum = XHG_QUANTUM;
        xhg_strncpy(tasks[i].name, "task", sizeof(tasks[i].name));
    }

    /* Task 0 is the idle/initial context running on the boot stack. */
    xhg_strncpy(tasks[0].name, "idle", sizeof(tasks[0].name));
    tasks[0].state = XHG_TASK_RUNNING;
    current = 0;
}

i32 task_current_pid(void)
{
    return (i32)tasks[current].pid;
}

/* Pick the next READY task round-robin from current; return current if none. */
static i32 pick_next_ready(void)
{
    i32 next = current;
    for (u32 i = 0; i < XHG_MAX_TASKS; i++) {
        next = (next + 1) % XHG_MAX_TASKS;
        if (tasks[next].state == XHG_TASK_READY)
            return next;
    }
    return current;
}

/* Cooperative schedule: pick the next READY task and switch via full frame. */
static void task_schedule(void)
{
    i32 next = pick_next_ready();

    /* No runnable task: fall back to idle (task 0). */
    if (tasks[next].state != XHG_TASK_READY)
        next = 0;

    if (next == current)
        return;

    i32 old = current;
    current = next;
    tasks[next].state = XHG_TASK_RUNNING;
    tasks[next].quantum = XHG_QUANTUM;
    xhg_switch_full(&tasks[old].rsp, tasks[next].rsp);
}

u32 task_yield(void)
{
    if (tasks[current].state == XHG_TASK_RUNNING)
        tasks[current].state = XHG_TASK_READY;
    task_schedule();
    return tasks[current].pid;
}

i32 task_create(const char *name, void (*entry)(void))
{
    for (u32 i = 1; i < XHG_MAX_TASKS; i++) {
        if (tasks[i].state != XHG_TASK_EXITED)
            continue;

        void *stack = kmalloc(TASK_STACK_SIZE);
        if (!stack)
            return XHG_ENOMEM;

        tasks[i].stack_base = (u64)stack;
        tasks[i].entry = entry;
        tasks[i].wait_channel = 0;
        tasks[i].exit_code = 0;
        tasks[i].quantum = XHG_QUANTUM;
        tasks[i].state = XHG_TASK_READY;
        xhg_strncpy(tasks[i].name, name, sizeof(tasks[i].name));

        /* Build the initial full interrupt frame. After the IRQ epilogue pops
         * r15..rax and skips vector/error, iretq jumps to task_trampoline with
         * kernel cs/ss and IF set.
         * Layout low -> high (matches struct xhg_frame):
         * r15..rax, vector, error, rip, cs, rflags, rsp, ss.
         * V1.3: the old order (rip, rflags, cs, ss) omitted rsp and shifted
         * cs/rflags, causing iretq to load a garbage ss -> #GP 0x200. */
        u64 *top = (u64 *)((u64)stack + TASK_STACK_SIZE);
        u64 stack_top = (u64)top;
        *(--top) = 0x10;                 /* ss */
        *(--top) = stack_top;            /* rsp (same-CPL, ignored by iretq) */
        *(--top) = 0x202;                /* rflags: IF set */
        *(--top) = 0x08;                 /* cs */
        *(--top) = (u64)task_trampoline; /* rip */
        *(--top) = 0;                    /* error */
        *(--top) = 0;                    /* vector */
        for (u32 r = 0; r < 15; r++)
            *(--top) = 0;                /* r15..rax */
        tasks[i].rsp = (u64)top;
        return (i32)tasks[i].pid;
    }
    return XHG_ERANGE;
}

void task_exit(i32 code)
{
    tasks[current].exit_code = code;
    tasks[current].state = XHG_TASK_EXITED;
    task_schedule();
}

i32 task_wait(u64 channel)
{
    tasks[current].state = XHG_TASK_BLOCKED;
    tasks[current].wait_channel = channel;
    task_schedule();
    return XHG_OK;
}

i32 task_wake(u64 channel)
{
    i32 n = 0;
    for (u32 i = 0; i < XHG_MAX_TASKS; i++) {
        if (tasks[i].state == XHG_TASK_BLOCKED &&
            tasks[i].wait_channel == channel) {
            tasks[i].state = XHG_TASK_READY;
            tasks[i].wait_channel = 0;
            n++;
        }
    }
    return n;
}

/* Tick-driven preemption. Called from the IRQ0 common with the saved frame
 * pointer. Decrements the current task's quantum; on expiry saves the frame
 * and returns the next task's frame pointer for the IRQ epilogue to switch to.
 * Returns 0 to stay on the current task. */
u64 task_preempt(struct xhg_frame *frame)
{
    if (tasks[current].state != XHG_TASK_RUNNING)
        return 0;

    if (tasks[current].quantum > 0) {
        tasks[current].quantum--;
        return 0;
    }

    /* Quantum expired: save the IRQ frame and pick the next READY task. */
    tasks[current].rsp = (u64)frame;
    tasks[current].state = XHG_TASK_READY;

    i32 next = pick_next_ready();
    if (next == current) {
        tasks[current].state = XHG_TASK_RUNNING;
        tasks[current].quantum = XHG_QUANTUM;
        return 0;
    }

    current = next;
    tasks[next].state = XHG_TASK_RUNNING;
    tasks[next].quantum = XHG_QUANTUM;
    task_preempt_switches++;
    return tasks[next].rsp;
}

/* IRQ0 entry: count the tick, acknowledge the PIC, then preempt if due.
 * V1.1: when a ring-3 user process is running, route to uproc_preempt so the
 * tick can switch user processes (CR3 + ring-3 frame); otherwise use the
 * kernel-task preempt path. */
u64 irq_tick_handler(struct xhg_frame *frame)
{
    timer_tick();
    /* V1.11: expire timed-out blocked user waiters before preemption. */
    uproc_tick();
    if (uproc_is_running())
        return uproc_preempt(frame);
    /* V1.8: kernel tasks run in the global kernel PML4; do not touch CR3 on
     * return (xhg_return_cr3=0 makes the stub skip the restore). */
    u64 next = task_preempt(frame);
    xhg_return_cr3 = 0;
    return next;
}

static const char *state_name(i32 state)
{
    switch (state) {
    case XHG_TASK_IDLE:    return "idle";
    case XHG_TASK_READY:   return "ready";
    case XHG_TASK_RUNNING: return "running";
    case XHG_TASK_BLOCKED: return "blocked";
    case XHG_TASK_EXITED:  return "exited";
    default:               return "?";
    }
}

void task_list(void)
{
    for (u32 i = 0; i < XHG_MAX_TASKS; i++) {
        if (tasks[i].state == XHG_TASK_EXITED)
            continue;
        console_puts("pid=");
        char tmp[12];
        u64 v = tasks[i].pid;
        i32 n = 0;
        while (v) {
            tmp[n++] = (char)('0' + v % 10);
            v /= 10;
        }
        while (n > 0)
            console_putc(tmp[--n]);
        console_puts(" name=");
        console_puts(tasks[i].name);
        console_puts(" state=");
        console_puts(state_name(tasks[i].state));
        console_puts(" quantum=");
        v = tasks[i].quantum;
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
