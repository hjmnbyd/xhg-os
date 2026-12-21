/* XHG Turbo X V1.14 — poster for the retry waiter.
 *
 * Spins to tick 40, then SEM_POST(1) wakes u_ae's infinite wait.
 * Prints AF: POST and exits 0.
 */
.text
.globl _start
_start:
spin:
    mov $5, %rax            /* XHG_SYS_TICKS */
    int $0x80
    cmp $40, %rax
    jge post
    mov $4, %rax            /* XHG_SYS_YIELD */
    int $0x80
    jmp spin

post:
    mov $16, %rax           /* XHG_SYS_SEM_POST */
    mov $1, %rdi            /* sem id 1 */
    int $0x80
    /* Returns 0 when a token is stored, or the woken count (>=1) when a
     * waiter is woken; only a negative code means failure. */
    cmp $0, %rax
    jl fail
    jmp ok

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
    .ascii "AF: POST\n"
msg_len = . - msg
fail:
    mov $2, %rax
    mov $2, %rdi
    lea failmsg(%rip), %rsi
    mov $failmsg_len, %rdx
    int $0x80
    mov $1, %rax
    mov $1, %rdi
    int $0x80

failmsg:
    .ascii "AF: POST_FAIL\n"
failmsg_len = . - failmsg
