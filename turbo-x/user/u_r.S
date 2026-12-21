/* XHG Turbo X V1.12 — semaphore waiter.
 *
 * SEM_WAIT(0, 0) blocks because sem0 is empty after u_p/u_q consumed the two
 * tokens. u_s POSTs sem0, waking this waiter with rax=0; it prints R: WOKEN
 * and exits 0.
 */
.text
.globl _start
_start:
    mov $15, %rax           /* XHG_SYS_SEM_WAIT */
    mov $0, %rdi            /* sem id 0 */
    xor %rsi, %rsi           /* timeout 0 = infinite */
    int $0x80

    cmp $0, %rax
    je woken

    mov $2, %rax
    mov $2, %rdi
    lea fail(%rip), %rsi
    mov $fail_len, %rdx
    int $0x80
    mov $1, %rax
    mov $1, %rdi
    int $0x80

woken:
    mov $2, %rax
    mov $2, %rdi
    lea msg(%rip), %rsi
    mov $msg_len, %rdx
    int $0x80
    mov $1, %rax
    xor %rdi, %rdi
    int $0x80

msg:
    .ascii "R: WOKEN\n"
msg_len = . - msg
fail:
    .ascii "R: FAIL\n"
fail_len = . - fail
