/* V1.0: ring-3 user program launch.
 *
 * Loads the embedded user ELF (built from user/hello.S), maps its PT_LOAD
 * segments and a user stack, then iretq into ring 3. The user program invokes
 * int 0x80 for write/exit; exit halts in user_exit_halt.
 */
#include "xhg.h"

/* Embedded user ELF blob produced by objcopy in build.sh. */
extern const u8 _binary_hello_elf_start[];
extern const u8 _binary_hello_elf_end[];

#define USER_STACK_VADDR 0x700000100000ULL
#define USER_STACK_PAGES 1

static void print_hex(u64 v)
{
    char tmp[17];
    i32 n = 0;
    if (v == 0) {
        console_putc('0');
        return;
    }
    while (v) {
        tmp[n++] = "0123456789abcdef"[v & 0xF];
        v >>= 4;
    }
    while (n > 0)
        console_putc(tmp[--n]);
}

static void print_dec(i64 v)
{
    char tmp[24];
    i32 n = 0;
    if (v < 0) {
        console_putc('-');
        v = -v;
    }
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

/* Called from the int 0x80 stub after the user program calls exit. */
void user_exit_halt(void)
{
    console_puts("\n[user] exited code=");
    print_dec(xhg_exit_code);
    console_puts("\n");
    for (;;)
        asm volatile("hlt");
}

void user_launch(void)
{
    user_exited = 0;

    u64 size = (u64)_binary_hello_elf_end - (u64)_binary_hello_elf_start;
    u64 entry = elf_load_user(_binary_hello_elf_start, size);
    if (entry == 0 || entry > 0x00007FFFFFFFFFFFULL) {
        console_puts("user load failed: ");
        print_dec((i64)entry);
        console_puts("\n");
        return;
    }

    u64 stack_phys = vm_alloc_phys(USER_STACK_PAGES);
    if (!stack_phys) {
        console_puts("user stack alloc failed\n");
        return;
    }
    i32 rc = vm_map_user(USER_STACK_VADDR, stack_phys, USER_STACK_PAGES,
                         PTE_RW | PTE_XD);
    if (rc != XHG_OK) {
        console_puts("user stack map failed: ");
        print_dec(rc);
        console_puts("\n");
        return;
    }
    u64 user_rsp = USER_STACK_VADDR + 4096;

    console_puts("[user] entering ring3 at 0x");
    print_hex(entry);
    console_puts("\n");

    /* Build the ring-3 interrupt frame and iretq. Stack low->high:
     * rip, cs, rflags, rsp, ss; push in reverse order. */
    asm volatile(
        "push $0x23\n"          /* ss = user data (RPL3) */
        "push %0\n"             /* rsp = user stack */
        "push $0x202\n"         /* rflags: IF set */
        "push $0x1B\n"          /* cs = user code (RPL3) */
        "push %1\n"             /* rip = entry */
        "iretq\n"
        :: "r"(user_rsp), "r"(entry) : "memory");
}
