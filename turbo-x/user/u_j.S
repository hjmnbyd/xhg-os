/* XHG Turbo X V1.11 — FIFO waiter #1 (oldest on channel 9).
 *
 * Blocks on channel 9 indefinitely. u_l wakes count=1, so this waiter is
 * resumed first and prints J: FIRST, then exits 0.
 */
.text
.globl _start
_start:
    mov $10, %rax           /* XHG_SYS_WAIT */
    mov $9, %rdi            /* channel 9 */
    xor %rsi, %rsi           /* timeout 0 = infinite */
    int $0x80

    mov $2, %rax
    mov $2, %rdi
    lea first(%rip), %rsi
    mov $first_len, %rdx
    int $0x80

    mov $1, %rax
    xor %rdi, %rdi
    int $0x80

first:
    .ascii "J: FIRST\n"
first_len = . - first
