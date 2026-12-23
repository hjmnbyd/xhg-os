/* XHG Turbo X V1.17 — timeout wins over destroy.
 *
 * SEM_INIT(1,0) then SEM_WAIT(1,5) expires with XHG_ETIMEDOUT (-9) before any
 * destroy. u_aj then spins to tick 20 and SEM_DESTROY(1) on the empty slot
 * returns 0 (no waiter to wake). Prints AJ: TIMEOUT_WIN and exits 0.
 */
.text
.globl _start
_start:
    mov $14, %rax           /* XHG_SYS_SEM_INIT */
    mov $1, %rdi            /* sem id 1 */
    xor %rsi, %rsi
    int $0x80

    mov $15, %rax           /* XHG_SYS_SEM_WAIT, 5-tick timeout */
    mov $1, %rdi
    mov $5, %rsi
    int $0x80
    cmp $-9, %rax           /* XHG_ETIMEDOUT */
    je after_timeout
    mov $2, %rax
    mov $2, %rdi
    lea failto(%rip), %rsi
    mov $failto_len, %rdx
    int $0x80
    mov $1, %rax
    mov $1, %rdi
    int $0x80

after_timeout:
spin:
    mov $5, %rax            /* XHG_SYS_TICKS */
    int $0x80
    cmp $20, %rax
    jge destroy
    mov $4, %rax            /* XHG_SYS_YIELD */
    int $0x80
    jmp spin

destroy:
    mov $18, %rax           /* XHG_SYS_SEM_DESTROY on empty sem1 */
    mov $1, %rdi
    int $0x80
    cmp $0, %rax
    je ok
    mov $2, %rax
    mov $2, %rdi
    lea faild(%rip), %rsi
    mov $faild_len, %rdx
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
    .ascii "AJ: TIMEOUT_WIN\n"
msg_len = . - msg
failto:
    .ascii "AJ: TIMEOUT_FAIL\n"
failto_len = . - failto
faild:
    .ascii "AJ: DESTROY_FAIL\n"
faild_len = . - faild
