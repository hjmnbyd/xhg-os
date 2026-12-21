/* XHG Turbo X V1.11 — timeout waiter.
 *
 * Waits on channel 8 with a 40-tick timeout (syscall 10, a2=40). No waker
 * arrives, so the kernel expires it and resumes with rax = XHG_ETIMEDOUT (-9).
 * Prints TIMEOUT_OK on the expected return, otherwise TIMEOUT_FAIL, then exits.
 *
 *   wait(channel, timeout) -> syscall 10
 *   write(2, msg, len)      -> syscall 2
 *   exit(0)                 -> syscall 1
 */
.text
.globl _start
_start:
    mov $10, %rax           /* XHG_SYS_WAIT */
    mov $8, %rdi            /* channel 8 */
    mov $40, %rsi           /* timeout 40 ticks */
    int $0x80

    cmp $-9, %rax           /* XHG_ETIMEDOUT */
    je timeout_ok

    mov $2, %rax
    mov $2, %rdi
    lea fail(%rip), %rsi
    mov $fail_len, %rdx
    int $0x80
    mov $1, %rax
    mov $1, %rdi            /* exit code 1: unexpected return */
    int $0x80

timeout_ok:
    mov $2, %rax
    mov $2, %rdi
    lea ok(%rip), %rsi
    mov $ok_len, %rdx
    int $0x80
    mov $1, %rax
    xor %rdi, %rdi
    int $0x80

ok:
    .ascii "I: TIMEOUT_OK\n"
ok_len = . - ok
fail:
    .ascii "I: TIMEOUT_FAIL\n"
fail_len = . - fail
