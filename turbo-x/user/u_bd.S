/* XHG Turbo X V1.20 — per-process fd isolation BD.
 * Opens d.txt O_CREAT|O_WRONLY, asserts fd==1 in its own table, yields,
 * writes 64 'D' bytes, closes. */
.text
.globl _start
_start:
    mov $6, %rax
    lea path(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $1, %rax
    jne fail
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

path: .ascii "d.txt\0"
msg: .ascii "DDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDD"
done: .ascii "BD: d.txt fd1 done\n"
done_len = . - done
err: .ascii "BD: FAIL d.txt\n"
err_len = . - err
