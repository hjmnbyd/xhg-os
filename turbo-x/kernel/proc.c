/* Process table, round-robin scheduler and cooperative context switch.
 *
 * V0.6 replaces the V0.4 yield skeleton with a real stack switch:
 *   - task_create allocates a kernel stack and builds an initial frame;
 *   - task_schedule picks the next READY task and calls xhg_switch;
 *   - task_wait blocks on a channel, task_wake resumes matching waiters;
 *   - task_exit marks the task EXITED and schedules the next one.
 *
 * This is cooperative scheduling: tasks yield, block or exit explicitly.
 * Preemptive tick-driven scheduling arrives with the timer milestone.
 */
#include "xhg.h"

#define TASK_STACK_SIZE 4096

static struct xhg_task tasks[XHG_MAX_TASKS];
static i32 current;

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

/* Pick the next READY task round-robin; fall back to idle (task 0). */
static void task_schedule(void)
{
    i32 next = current;
    for (u32 i = 0; i < XHG_MAX_TASKS; i++) {
        next = (next + 1) % XHG_MAX_TASKS;
        if (tasks[next].state == XHG_TASK_READY)
            break;
    }

    if (tasks[next].state != XHG_TASK_READY)
        next = 0; /* no runnable task: idle */

    if (next == current)
        return;

    i32 old = current;
    current = next;
    tasks[next].state = XHG_TASK_RUNNING;
    xhg_switch(&tasks[old].rsp, tasks[next].rsp);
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
        tasks[i].state = XHG_TASK_READY;
        xhg_strncpy(tasks[i].name, name, sizeof(tasks[i].name));

        /* Build the initial frame: after xhg_switch pops r15..rbx, ret jumps
         * to task_trampoline. Layout low -> high: r15,r14,r13,r12,rbp,rbx,ret. */
        u64 *top = (u64 *)((u64)stack + TASK_STACK_SIZE);
        *(--top) = (u64)task_trampoline;
        *(--top) = 0; /* rbx */
        *(--top) = 0; /* rbp */
        *(--top) = 0; /* r12 */
        *(--top) = 0; /* r13 */
        *(--top) = 0; /* r14 */
        *(--top) = 0; /* r15 */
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
        console_puts("\n");
    }
}
