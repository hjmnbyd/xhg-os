/* XHG Turbo X V1.17 — destroyer for the reinit race.
 *
 * Spins to tick 10, then SEM_DESTROY(2) wakes u_ak with XHG_EDESTROY.
 * Prints AL: DESTROY and exits 0.
 */
.text
.globl _start
_start:
spin:
    mov $5, %rax            /* XHG_SYS_TICKS */
    int $0x80
    cmp $10, %rax
    jge destroy
    mov $4, %rax            /* XHG_SYS_YIELD */
    int $0x80
    jmp spin

destroy:
    mov $18, %rax           /* XHG_SYS_SEM_DESTROY */
    mov $2, %rdi            /* sem id 2 */
    int $0x80
    cmp $0, %rax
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
    .ascii "AL: DESTROY\n"
msg_len = . - msg
fail:
    .ascii "AL: DESTROY_FAIL\n"
fail_len = . - fail
