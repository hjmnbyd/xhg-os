/* XHG Turbo X V1.19 — fd-lock stress AU.
 * Opens p2.txt O_CREAT|O_WRONLY, yields, writes 64 'B' bytes, closes, reopens
 * O_RDONLY, reads back, closes and exits 0. */
.text
.globl _start
_start:
    mov $6, %rax
    lea path(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $0, %rax
    jl fail
    mov %rax, %r12

    mov $4, %rax
    int $0x80

    mov $12, %rax
    mov %r12, %rdi
    lea msg(%rip), %rsi
    mov $64, %rdx
    int $0x80
    cmp $0, %rax
    jl fail

    mov $8, %rax
    mov %r12, %rdi
    int $0x80

    mov $6, %rax
    lea path(%rip), %rdi
    xor %rsi, %rsi
    int $0x80
    cmp $0, %rax
    jl fail
    mov %rax, %r12

    sub $64, %rsp
    mov $7, %rax
    mov %r12, %rdi
    mov %rsp, %rsi
    mov $64, %rdx
    int $0x80
    cmp $0, %rax
    jle fail

    mov $8, %rax
    mov %r12, %rdi
    int $0x80

    mov $2, %rax
    mov $2, %rdi
    lea done(%rip), %rsi
    mov $done_len, %rdx
    int $0x80

    mov $1, %rax
    xor %rdi, %rdi
    int $0x80

fail:
    mov $2, %rax
    mov $2, %rdi
    lea err(%rip), %rsi
    mov $err_len, %rdx
    int $0x80
    mov $1, %rax
    mov $1, %rdi
    int $0x80

path: .ascii "p2.txt\0"
msg: .ascii "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB"
done: .ascii "AU: p2.txt done\n"
done_len = . - done
err: .ascii "AU: FAIL p2.txt\n"
err_len = . - err
