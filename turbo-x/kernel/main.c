/* XHG Turbo X — kernel main entry for the V0.3 native skeleton. */
#include "xhg.h"

volatile u64 xhg_ticks = 0;
i32          xhg_exit_code = 0;

static void print_boot_info(void)
{
    console_puts(XHG_VERSION_STRING);
    console_puts("\n");
    console_puts("Native 64-bit long-mode kernel skeleton\n");
    console_puts("ABI: XHG64 native system calls; Linux compatibility layer disabled\n");
    console_puts("Services: exit, write, version, yield, ticks\n");
}

void kmain(void)
{
    console_init();
    print_boot_info();

    for (;;)
        asm volatile("hlt");
}
