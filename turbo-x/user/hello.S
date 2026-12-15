/* XHG Turbo X V1.0 — minimal ring-3 demo program.
 *
 * Linked at 0x700000000000, loaded by the kernel ELF loader, and entered via
 * iretq into ring 3. It uses the native XHG64 int 0x80 syscall gate:
 *   rax = call number, rdi/rsi/rdx = args, rax = result.
 *
 *   write(2, msg, len)  -> syscall 2
 *   exit(0)             -> syscall 1
 */
.text
.globl _start
_start:
    mov $2, %rax            /* XHG_SYS_WRITE */
    mov $2, %rdi           /* fd = stderr */
    lea msg(%rip), %rsi     /* buf */
    mov $msg_len, %rdx      /* len */
    int $0x80

    mov $1, %rax            /* XHG_SYS_EXIT */
    xor %rdi, %rdi          /* code = 0 */
    int $0x80

msg:
    .ascii "hello from ring3\n"
msg_len = . - msg
