/* XHG Turbo X V1.14 — destroy resets the slot.
 *
 * SEM_INIT(2, 5) stores 5 tokens; SEM_DESTROY(2) resets the slot;
 * SEM_COUNT(2) must read 0 afterwards. Prints AG: RESET_OK and exits 0.
 */
.text
.globl _start
_start:
    mov $14, %rax           /* XHG_SYS_SEM_INIT */
    mov $2, %rdi            /* sem id 2 */
    mov $5, %rsi            /* initial 5 tokens */
    int $0x80

    mov $18, %rax           /* XHG_SYS_SEM_DESTROY */
    mov $2, %rdi
    int $0x80
    cmp $0, %rax
    je count
    mov $2, %rax
    mov $2, %rdi
    lea faild(%rip), %rsi
    mov $faild_len, %rdx
    int $0x80
    mov $1, %rax
    mov $1, %rdi
    int $0x80

count:
    mov $17, %rax           /* XHG_SYS_SEM_COUNT */
    mov $2, %rdi
    int $0x80
    cmp $0, %rax
    je ok
    mov $2, %rax
    mov $2, %rdi
    lea failc(%rip), %rsi
    mov $failc_len, %rdx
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
    .ascii "AG: RESET_OK\n"
msg_len = . - msg
faild:
    .ascii "AG: DESTROY_FAIL\n"
faild_len = . - faild
failc:
    .ascii "AG: COUNT_FAIL\n"
failc_len = . - failc
