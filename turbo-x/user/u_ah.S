/* XHG Turbo X V1.17 — destroy wins over timeout.
 *
 * SEM_INIT(0,0) then SEM_WAIT(0,30) blocks with a 30-tick deadline. u_ai
 * destroys sem0 at tick 5, so u_ah resumes with XHG_EDESTROY (-10) before
 * the deadline expires. Prints AH: DESTROY_WIN and exits 0.
 */
.text
.globl _start
_start:
    mov $14, %rax           /* XHG_SYS_SEM_INIT */
    mov $0, %rdi            /* sem id 0 */
    xor %rsi, %rsi
    int $0x80

    mov $15, %rax           /* XHG_SYS_SEM_WAIT, 30-tick timeout */
    mov $0, %rdi
    mov $30, %rsi
    int $0x80

    cmp $-10, %rax          /* XHG_EDESTROY */
    je ok
    mov $2, %rax
    mov $2, %rdi
    lea fail(%rip), %rsi
    mov $fail_len, %rdx
    int $0x80
    mov $1, %rax
    mov $1, %rdi
    int $0x80

ok:
    mov $2, %rax
    mov $2, %rdi
    lea msg(%rip), %rsi
    mov $msg_len, %rdx
    int $0x80
    mov $1, %rax
    xor %rdi, %rdi
    int $0x80

msg:
    .ascii "AH: DESTROY_WIN\n"
msg_len = . - msg
fail:
    .ascii "AH: DESTROY_FAIL\n"
fail_len = . - fail
