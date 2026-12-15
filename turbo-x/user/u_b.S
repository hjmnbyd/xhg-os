/* XHG Turbo X V1.1 — ring-3 demo process B.
 *
 * Linked at 0x700000000000, loaded into its own address space. Prints a line,
 * then busy-spins without yielding so the PIT tick preempts it after its
 * quantum; the scheduler switches back to A. Repeats, then exits.
 *
 *   write(2, msg, len) -> syscall 2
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

    /* Busy spin: no yield, so the tick must preempt us. */
    mov $300000, %rcx
2:
    dec %rcx
    jnz 2b

    dec %r12
    jnz 1b

    mov $1, %rax            /* XHG_SYS_EXIT */
    xor %rdi, %rdi
    int $0x80

msg:
    .ascii "B: hello from user B\n"
msg_len = . - msg
