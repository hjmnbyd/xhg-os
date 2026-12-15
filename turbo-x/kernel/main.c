/* XHG Turbo X — kernel main entry. */
#include "xhg.h"

volatile u64 xhg_ticks = 0;
i32          xhg_exit_code = 0;

static void print_boot_info(void)
{
    console_puts(XHG_VERSION_STRING);
    console_puts("\n");
    console_puts("Native 64-bit long-mode kernel\n");
    console_puts("ABI: XHG64 native system calls; Linux compatibility layer disabled\n");
    console_puts("Modules: GDT/IDT, heap, real paging W^X, context switch, wait/wake, PIT timer, preemptive scheduling, MFS/VFS, ELF loader, ring-3 multi-tasking, shell\n");
    vm_print_status();
}

void kmain(void)
{
    console_init();
    gdt_init();
    idt_init();
    mm_init();
    vm_init();
    tasks_init();

    print_boot_info();
    timer_init();
    shell_run_line("help");

    for (;;)
        asm volatile("hlt");
}
