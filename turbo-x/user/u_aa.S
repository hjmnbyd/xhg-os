/* XHG Turbo X V1.13 — poster + token cap.
 *
 * Spins to tick 40, then SEM_POST(0) wakes the retrying u_z. Then stores two
 * tokens on sem1 (u_ab consumes them). Finally fills sem2 to the 1024-token
 * cap: 1024 successful POSTs, the 1025th must return XHG_ERANGE (-5). Prints
 * AA: POST2 and exits 0.
 */
.text
.globl _start
_start:
    mov $5, %rax            /* XHG_SYS_TICKS */
    int $0x80
    cmp $40, %rax
    jge post0

    mov $4, %rax            /* XHG_SYS_YIELD */
    int $0x80
    jmp _start

post0:
    mov $16, %rax           /* XHG_SYS_SEM_POST */
    mov $0, %rdi            /* sem id 0 */
    int $0x80

    /* store two tokens on sem1 */
    mov $16, %rax
    mov $1, %rdi
    int $0x80
    mov $16, %rax
    mov $1, %rdi
    int $0x80

    /* fill sem2 to the cap (1024 tokens) */
    xor %rcx, %rcx          /* successful post count */
cap_loop:
    mov $16, %rax
    mov $2, %rdi
    int $0x80
    cmp $0, %rax
    jne cap_check
    inc %rcx
    jmp cap_loop

cap_check:
    cmp $-5, %rax           /* XHG_ERANGE */
    jne cap_fail
    cmp $1024, %rcx
    jne cap_fail

    mov $2, %rax
    mov $2, %rdi
    lea msg(%rip), %rsi
    mov $msg_len, %rdx
    int $0x80
    mov $1, %rax
    xor %rdi, %rdi
    int $0x80

cap_fail:
    mov $2, %rax
    mov $2, %rdi
    lea fail(%rip), %rsi
    mov $fail_len, %rdx
    int $0x80
    mov $1, %rax
    mov $1, %rdi
    int $0x80

msg:
    .ascii "AA: POST2\n"
msg_len = . - msg
fail:
    .ascii "AA: CAP_FAIL\n"
fail_len = . - fail
