/* XHG Turbo X V1.11 — wake-all on channel 9.
 *
 * Wakes all remaining waiters (count=0) on channel 9, then exits 0.
 * u_k resumes after u_j already ran.
 */
.text
.globl _start
_start:
    mov $11, %rax           /* XHG_SYS_WAKE */
    mov $9, %rdi            /* channel 9 */
    xor %rsi, %rsi           /* count=0: wake all */
    int $0x80

    mov $2, %rax
    mov $2, %rdi
    lea sent(%rip), %rsi
    mov $sent_len, %rdx
    int $0x80

    mov $1, %rax
    xor %rdi, %rdi
    int $0x80

sent:
    .ascii "M: WAKE_ALL\n"
sent_len = . - sent
