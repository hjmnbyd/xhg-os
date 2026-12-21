/* XHG Turbo X V1.13 — stored-token consumer.
 *
 * u_aa stores two tokens on sem1 at tick 40. u_ab polls SEM_COUNT(1) until it
 * reaches 2 (with a tick timeout), then two SEM_WAIT(1,0) consume them.
 * Prints AB: STORED2 and exits 0.
 */
.text
.globl _start
_start:
    /* Poll until sem1 has 2 stored tokens (u_aa posts at tick 40). */
poll:
    mov $5, %rax            /* XHG_SYS_TICKS */
    int $0x80
    cmp $200, %rax
    jge poll_timeout
    mov $17, %rax           /* XHG_SYS_SEM_COUNT */
    mov $1, %rdi            /* sem id 1 */
    int $0x80
    cmp $2, %rax
    je count_ok
    mov $4, %rax            /* XHG_SYS_YIELD */
    int $0x80
    jmp poll

poll_timeout:
    mov $2, %rax
    mov $2, %rdi
    lea failc(%rip), %rsi
    mov $failc_len, %rdx
    int $0x80
    mov $1, %rax
    mov $1, %rdi
    int $0x80

count_ok:
    mov $15, %rax           /* XHG_SYS_SEM_WAIT */
    mov $1, %rdi
    xor %rsi, %rsi
    int $0x80
    cmp $0, %rax
    je first
    jmp fail_wait

first:
    mov $15, %rax
    mov $1, %rdi
    xor %rsi, %rsi
    int $0x80
    cmp $0, %rax
    je ok
    jmp fail_wait

ok:
    mov $2, %rax
    mov $2, %rdi
    lea msg(%rip), %rsi
    mov $msg_len, %rdx
    int $0x80
    mov $1, %rax
    xor %rdi, %rdi
    int $0x80

fail_wait:
    mov $2, %rax
    mov $2, %rdi
    lea failw(%rip), %rsi
    mov $failw_len, %rdx
    int $0x80
    mov $1, %rax
    mov $1, %rdi
    int $0x80

msg:
    .ascii "AB: STORED2\n"
msg_len = . - msg
failc:
    .ascii "AB: COUNT_FAIL\n"
failc_len = . - failc
failw:
    .ascii "AB: WAIT_FAIL\n"
failw_len = . - failw
