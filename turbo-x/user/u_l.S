/* XHG Turbo X V1.11 — wake-one on channel 9.
 *
 * Wakes only the oldest waiter (count=1) on channel 9, then exits 0.
 * u_j (oldest) resumes; u_k stays blocked.
 */
.text
.globl _start
_start:
    mov $11, %rax           /* XHG_SYS_WAKE */
    mov $9, %rdi            /* channel 9 */
    mov $1, %rsi            /* count=1: oldest waiter only */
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
    .ascii "L: WAKE_ONE\n"
sent_len = . - sent
