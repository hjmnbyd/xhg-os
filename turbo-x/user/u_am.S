/* XHG Turbo X V1.17 — re-init with tokens wakes the re-blocked waiter.
 *
 * Spins to tick 15, then SEM_INIT(2,3). u_ak re-blocked on the fresh
 * incarnation after EDESTROY; the V1.17 wake-on-init path wakes it with
 * rax=0. Prints AM: REINIT and exits 0.
 */
.text
.globl _start
_start:
spin:
    mov $5, %rax            /* XHG_SYS_TICKS */
    int $0x80
    cmp $15, %rax
    jge init
    mov $4, %rax            /* XHG_SYS_YIELD */
    int $0x80
    jmp spin

init:
    mov $14, %rax           /* XHG_SYS_SEM_INIT */
    mov $2, %rdi            /* sem id 2 */
    mov $3, %rsi            /* 3 fresh tokens */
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
    .ascii "AM: REINIT\n"
msg_len = . - msg
fail:
    .ascii "AM: REINIT_FAIL\n"
fail_len = . - fail
