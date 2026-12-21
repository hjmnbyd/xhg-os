/* XHG Turbo X V1.12 — semaphore timeout.
 *
 * SEM_WAIT(1, 40) on an uninitialized semaphore blocks for 40 ticks with no
 * POST; the kernel expires it and resumes with rax = XHG_ETIMEDOUT (-9).
 * Prints T: TIMEOUT_OK and exits 0; any other return prints T: FAIL.
 */
.text
.globl _start
_start:
    mov $15, %rax           /* XHG_SYS_SEM_WAIT */
    mov $1, %rdi            /* sem id 1 */
    mov $40, %rsi           /* timeout 40 ticks */
    int $0x80

    cmp $-9, %rax
    je timeout_ok

    mov $2, %rax
    mov $2, %rdi
    lea fail(%rip), %rsi
    mov $fail_len, %rdx
    int $0x80
    mov $1, %rax
    mov $1, %rdi
    int $0x80

timeout_ok:
    mov $2, %rax
    mov $2, %rdi
    lea msg(%rip), %rsi
    mov $msg_len, %rdx
    int $0x80
    mov $1, %rax
    xor %rdi, %rdi
    int $0x80

msg:
    .ascii "T: TIMEOUT_OK\n"
msg_len = . - msg
fail:
    .ascii "T: FAIL\n"
fail_len = . - fail
