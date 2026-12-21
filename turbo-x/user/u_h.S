/* XHG Turbo X V1.10 — ring-3 waker.
 *
 * Wakes channel 7 (syscall 11), which unblocks u_g, then prints a marker and
 * exits 0.
 *
 *   wake(channel)      -> syscall 11
 *   write(2, msg, len)  -> syscall 2
 *   exit(0)             -> syscall 1
 */
.text
.globl _start
_start:
    mov $2, %rax            /* XHG_SYS_WRITE */
    mov $2, %rdi
    lea waking(%rip), %rsi
    mov $waking_len, %rdx
    int $0x80

    mov $11, %rax           /* XHG_SYS_WAKE */
    mov $7, %rdi            /* channel 7 */
    int $0x80

    mov $2, %rax            /* XHG_SYS_WRITE */
    mov $2, %rdi
    lea sent(%rip), %rsi
    mov $sent_len, %rdx
    int $0x80

    mov $1, %rax            /* XHG_SYS_EXIT */
    xor %rdi, %rdi
    int $0x80

waking:
    .ascii "H: waking channel 7\n"
waking_len = . - waking
sent:
    .ascii "H: wake sent\n"
sent_len = . - sent
