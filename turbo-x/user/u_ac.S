/* XHG Turbo X V1.14 — destroy target.
 *
 * SEM_INIT(0,0) then SEM_WAIT(0,0) blocks infinitely. u_ad destroys sem0 at
 * tick 30; the waiter resumes with rax = XHG_EDESTROY (-10). Prints
 * AC: DESTROYED and exits 0.
 */
.text
.globl _start
_start:
    mov $14, %rax           /* XHG_SYS_SEM_INIT */
    mov $0, %rdi            /* sem id 0 */
    xor %rsi, %rsi
    int $0x80

    mov $15, %rax           /* XHG_SYS_SEM_WAIT, infinite */
    mov $0, %rdi
    xor %rsi, %rsi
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
    .ascii "AC: DESTROYED\n"
msg_len = . - msg
fail:
    .ascii "AC: DESTROY_FAIL\n"
fail_len = . - fail
