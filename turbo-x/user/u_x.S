/* XHG Turbo X V1.13 — multi-token consumer #2.
 *
 * SEM_WAIT(0, 0) consumes the second token (count 2 -> 1), returns 0, prints
 * X: GOT2, exits 0.
 */
.text
.globl _start
_start:
    mov $15, %rax           /* XHG_SYS_SEM_WAIT */
    mov $0, %rdi            /* sem id 0 */
    xor %rsi, %rsi           /* timeout 0 = infinite */
    int $0x80

    cmp $0, %rax
    je got

    mov $2, %rax
    mov $2, %rdi
    lea fail(%rip), %rsi
    mov $fail_len, %rdx
    int $0x80
    mov $1, %rax
    mov $1, %rdi
    int $0x80

got:
    mov $2, %rax
    mov $2, %rdi
    lea msg(%rip), %rsi
    mov $msg_len, %rdx
    int $0x80
    mov $1, %rax
    xor %rdi, %rdi
    int $0x80

msg:
    .ascii "X: GOT2\n"
msg_len = . - msg
fail:
    .ascii "X: FAIL\n"
fail_len = . - fail
