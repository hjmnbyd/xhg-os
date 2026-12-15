/* Minimal native shell command parser. */
#include "xhg.h"

static void print_dec(u64 v)
{
    char tmp[24];
    i32 n = 0;
    if (v == 0) {
        console_putc('0');
        return;
    }
    while (v) {
        tmp[n++] = (char)('0' + v % 10);
        v /= 10;
    }
    while (n > 0)
        console_putc(tmp[--n]);
}

/* Demo worker: proves the context switch path by printing its pid and
 * exiting. Created by the `spawn` command; runs on its own kernel stack. */
static void demo_worker(void)
{
    console_puts("[worker] hello from pid=");
    print_dec((u64)task_current_pid());
    console_puts("\n");
    task_exit(0);
}

void shell_run_line(const char *line)
{
    if (!line || xhg_strlen(line) == 0)
        return;

    if (xhg_strcmp(line, "help") == 0) {
        console_puts("Commands: help, version, ls, pginfo, tasks, spawn, ticks, exit\n");
    } else if (xhg_strcmp(line, "ticks") == 0) {
        console_puts("ticks=");
        print_dec(xhg_ticks);
        console_puts("\n");
    } else if (xhg_strcmp(line, "pginfo") == 0) {
        vm_print_status();
    } else if (xhg_strcmp(line, "version") == 0) {
        console_puts(XHG_VERSION_STRING);
        console_puts("\n");
    } else if (xhg_strcmp(line, "ls") == 0) {
        vfs_list();
    } else if (xhg_strcmp(line, "tasks") == 0) {
        task_list();
    } else if (xhg_strcmp(line, "spawn") == 0) {
        i32 pid = task_create("worker", demo_worker);
        if (pid < 0) {
            console_puts("spawn failed: ");
            print_dec((u64)(-pid));
            console_puts("\n");
        } else {
            console_puts("spawned pid=");
            print_dec((u64)pid);
            console_puts("\n");
            task_yield();
        }
    } else if (xhg_strcmp(line, "exit") == 0) {
        xhg_exit_code = 0;
    } else {
        console_puts("unknown command: ");
        console_puts(line);
        console_puts("\n");
    }
}
