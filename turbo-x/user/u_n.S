/* XHG Turbo X V1.11 — tick spinner companion.
 *
 * Keeps the scheduler alive while u_i waits for its 40-tick timeout: reads
 * xhg_ticks (syscall 5) and yields until ticks >= 80, then exits 0. This
 * guarantees a READY process exists while u_i is blocked.
 */
.text
.globl _start
_start:
    mov $5, %rax            /* XHG_SYS_TICKS */
    int $0x80
    cmp $80, %rax
    jge done

    mov $4, %rax            /* XHG_SYS_YIELD */
    int $0x80
    jmp _start

done:
    mov $1, %rax
    xor %rdi, %rdi
    int $0x80
