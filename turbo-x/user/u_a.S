/* XHG Turbo X V1.1 — ring-3 demo process A.
 *
 * Linked at 0x700000000000, loaded into its own address space. Prints a line,
 * yields via syscall 4, repeats, then exits. The tick scheduler round-robins
 * between A and B.
 *
 *   write(2, msg, len) -> syscall 2
 *   yield()             -> syscall 4
 *   exit(0)             -> syscall 1
 */
.text
.globl _start
_start:
    mov $6, %r12            /* repeat count */
1:
    mov $2, %rax            /* XHG_SYS_WRITE */
    mov $2, %rdi            /* fd = stderr */
    lea msg(%rip), %rsi
    mov $msg_len, %rdx
    int $0x80

    mov $4, %rax            /* XHG_SYS_YIELD */
    int $0x80

    dec %r12
    jnz 1b

    mov $1, %rax            /* XHG_SYS_EXIT */
    xor %rdi, %rdi
    int $0x80

msg:
    .ascii "A: hello from user A\n"
msg_len = . - msg
