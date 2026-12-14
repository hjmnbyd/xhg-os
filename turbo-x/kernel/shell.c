/* Minimal native shell command parser. */
#include "xhg.h"

void shell_run_line(const char *line)
{
    if (!line || xhg_strlen(line) == 0)
        return;

    if (xhg_strcmp(line, "help") == 0) {
        console_puts("Commands: help, version, ls, pginfo, exit\n");
    } else if (xhg_strcmp(line, "pginfo") == 0) {
        vm_print_status();
    } else if (xhg_strcmp(line, "version") == 0) {
        console_puts(XHG_VERSION_STRING);
        console_puts("\n");
    } else if (xhg_strcmp(line, "ls") == 0) {
        vfs_list();
    } else if (xhg_strcmp(line, "exit") == 0) {
        xhg_exit_code = 0;
    } else {
        console_puts("unknown command: ");
        console_puts(line);
        console_puts("\n");
    }
}
