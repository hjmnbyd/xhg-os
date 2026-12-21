/* XHG Turbo X V1.14 — multi-round timeout retry.
 *
 * Three rounds of SEM_WAIT(1, 10) each expire with rax = -9
 * (XHG_ETIMEDOUT); after the third timeout it waits infinitely on sem1 and
 * is woken by u_af's POST at tick 40 with rax = 0. Prints AE: RETRY3_OK and
 * exits 0.
 */
.text
.globl _start
_start:
    xor %rcx, %rcx          /* timeout round counter */
round:
    mov $15, %rax           /* XHG_SYS_SEM_WAIT */
    mov $1, %rdi            /* sem id 1 */
    mov $10, %rsi           /* 10-tick timeout */
    int $0x80
    cmp $-9, %rax           /* XHG_ETIMEDOUT */
    je next_round
    mov $2, %rax
    mov $2, %rdi
    lea failto(%rip), %rsi
    mov $failto_len, %rdx
    int $0x80
    mov $1, %rax
    mov $1, %rdi
    int $0x80

next_round:
    inc %rcx
    cmp $3, %rcx
    jl round

    /* Infinite wait for u_af's POST. */
    mov $15, %rax
    mov $1, %rdi
    xor %rsi, %rsi
    int $0x80
    cmp $0, %rax
    je ok
    mov $2, %rax
    mov $2, %rdi
    lea failw(%rip), %rsi
    mov $failw_len, %rdx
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
    .ascii "AE: RETRY3_OK\n"
msg_len = . - msg
failto:
    .ascii "AE: TIMEOUT_FAIL\n"
failto_len = . - failto
failw:
    .ascii "AE: WAKE_FAIL\n"
failw_len = . - failw
