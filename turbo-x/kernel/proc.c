/* Process table and cooperative yield skeleton. Full context switch and
 * wait/wake are added after the memory isolation layer. */
#include "xhg.h"

static struct xhg_task tasks[XHG_MAX_TASKS];
static i32 current;

void tasks_init(void)
{
    for (u32 i = 0; i < XHG_MAX_TASKS; i++) {
        tasks[i].pid = i + 1;
        tasks[i].entry = 0;
        tasks[i].rsp = 0;
        tasks[i].state = XHG_TASK_EXITED;
        xhg_strncpy(tasks[i].name, "task", sizeof(tasks[i].name));
    }

    xhg_strncpy(tasks[0].name, "idle", sizeof(tasks[0].name));
    tasks[0].state = XHG_TASK_RUNNING;
    current = 0;
}

i32 task_current_pid(void)
{
    return (i32)tasks[current].pid;
}

u32 task_yield(void)
{
    tasks[current].state = XHG_TASK_READY;
    current = (current + 1) % XHG_MAX_TASKS;
    tasks[current].state = XHG_TASK_RUNNING;
    return tasks[current].pid;
}
