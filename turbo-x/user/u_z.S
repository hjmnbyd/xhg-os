/* XHG Turbo X V1.13 — timeout then retry.
 *
 * SEM_WAIT(0, 30) blocks on empty sem0 and expires with rax = -9
 * (XHG_ETIMEDOUT). The process retries SEM_WAIT(0, 0), blocks again, and is
 * woken by u_aa's POST(0) with rax = 0. Prints Z: RETRY_OK and exits 0.
 */
.text
.globl _start
_start:
    mov $15, %rax           /* XHG_SYS_SEM_WAIT */
    mov $0, %rdi            /* sem id 0 */
    mov $30, %rsi           /* timeout 30 ticks */
    int $0x80

    cmp $-9, %rax
    je retry
    /* first wait did not time out: fail */
    mov $2, %rax
    mov $2, %rdi
    lea fail1(%rip), %rsi
    mov $fail1_len, %rdx
    int $0x80
    mov $1, %rax
    mov $1, %rdi
    int $0x80

retry:
    mov $15, %rax           /* XHG_SYS_SEM_WAIT, infinite */
    mov $0, %rdi
    xor %rsi, %rsi
    int $0x80

    cmp $0, %rax
    je ok
    mov $2, %rax
    mov $2, %rdi
    lea fail2(%rip), %rsi
    mov $fail2_len, %rdx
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
    .ascii "Z: RETRY_OK\n"
msg_len = . - msg
fail1:
    .ascii "Z: TIMEOUT_FAIL\n"
fail1_len = . - fail1
fail2:
    .ascii "Z: RETRY_FAIL\n"
fail2_len = . - fail2
