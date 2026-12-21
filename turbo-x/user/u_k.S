/* XHG Turbo X V1.11 — FIFO waiter #2 (second on channel 9).
 *
 * Blocks on channel 9 indefinitely. u_l wakes count=1 (only u_j), so this
 * waiter stays blocked until u_m wakes all; it then prints K: SECOND.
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
    lea second(%rip), %rsi
    mov $second_len, %rdx
    int $0x80

    mov $1, %rax
    xor %rdi, %rdi
    int $0x80

second:
    .ascii "K: SECOND\n"
second_len = . - second
