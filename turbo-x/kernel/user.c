/* XHG Turbo X V1.1 — ring-3 multi-tasking launch.
 *
 * Loads the embedded user programs (u_a.elf, u_b.elf) into separate address
 * spaces, creates user processes, and enters the first one via xhg_iretq_frame.
 * The PIT tick and syscall exit/yield paths switch between them.
 */
#include "xhg.h"

/* Embedded user ELF blobs produced by objcopy in build.sh. */
extern const u8 _binary_u_a_elf_start[];
extern const u8 _binary_u_a_elf_end[];
extern const u8 _binary_u_b_elf_start[];
extern const u8 _binary_u_b_elf_end[];

/* Called from the int 0x80 stub after the last user process exits. */
void user_exit_halt(void)
{
    console_puts("\n[user] all user processes exited code=");
    char tmp[12];
    i32 n = 0;
    i64 v = xhg_exit_code;
    if (v < 0) {
        console_putc('-');
        v = -v;
    }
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
    for (;;)
        asm volatile("hlt");
}

void user_launch(void)
{
    uproc_init();

    u64 a_size = (u64)_binary_u_a_elf_end - (u64)_binary_u_a_elf_start;
    i32 pa = uproc_create("u_a", _binary_u_a_elf_start, a_size);
    if (pa < 0) {
        console_puts("u_a create failed: ");
        console_puts("?\n");
        return;
    }

    u64 b_size = (u64)_binary_u_b_elf_end - (u64)_binary_u_b_elf_start;
    i32 pb = uproc_create("u_b", _binary_u_b_elf_start, b_size);
    if (pb < 0) {
        console_puts("u_b create failed\n");
        return;
    }

    console_puts("[user] launched pid=");
    char tmp[12];
    i32 n = 0;
    u64 v = (u64)pa;
    while (v) { tmp[n++] = (char)('0' + v % 10); v /= 10; }
    while (n > 0) console_putc(tmp[--n]);
    console_puts(" and pid=");
    n = 0;
    v = (u64)pb;
    while (v) { tmp[n++] = (char)('0' + v % 10); v /= 10; }
    while (n > 0) console_putc(tmp[--n]);
    console_puts("\n");

    u64 frame = uproc_enter_first();
    if (!frame) {
        console_puts("[user] no ready process\n");
        return;
    }
    xhg_iretq_frame(frame);
}
