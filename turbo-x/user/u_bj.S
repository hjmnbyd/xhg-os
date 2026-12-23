/* XHG Turbo X V1.23 — system-wide fd budget, challenger process.
 * u_bi holds 10 fds; u_bj opens b1..b10 (global 20 = VFS_GLOBAL_FD_MAX).
 * The 11th open must return EMFILE (-11) even though its own per-process cap
 * (16) allows it. Closing fd 1 frees one global slot; retrying b11 succeeds
 * (fd 1 recycled). Then close all fds, POST sem0 to wake u_bi, exit 0. */
.text
.globl _start
_start:
    /* Wait until u_bi holds its 10 fds and posts sem1. */
    mov $15, %rax
    mov $1, %rdi
    mov $200, %rsi
    int $0x80
    cmp $0, %rax
    jne fail

    /* Open b1..b10 (O_CREAT|O_WRONLY), expect fd 1..10, write 'B' each. */
    mov $6, %rax
    lea b1(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $1, %rax
    jne fail
    mov $12, %rax
    mov $1, %rdi
    lea wmsg(%rip), %rsi
    mov $1, %rdx
    int $0x80
    cmp $0, %rax
    jl fail

    mov $6, %rax
    lea b2(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $2, %rax
    jne fail
    mov $12, %rax
    mov $2, %rdi
    lea wmsg(%rip), %rsi
    mov $1, %rdx
    int $0x80
    cmp $0, %rax
    jl fail

    mov $6, %rax
    lea b3(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $3, %rax
    jne fail
    mov $12, %rax
    mov $3, %rdi
    lea wmsg(%rip), %rsi
    mov $1, %rdx
    int $0x80
    cmp $0, %rax
    jl fail

    mov $6, %rax
    lea b4(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $4, %rax
    jne fail
    mov $12, %rax
    mov $4, %rdi
    lea wmsg(%rip), %rsi
    mov $1, %rdx
    int $0x80
    cmp $0, %rax
    jl fail

    mov $6, %rax
    lea b5(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $5, %rax
    jne fail
    mov $12, %rax
    mov $5, %rdi
    lea wmsg(%rip), %rsi
    mov $1, %rdx
    int $0x80
    cmp $0, %rax
    jl fail

    mov $6, %rax
    lea b6(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $6, %rax
    jne fail
    mov $12, %rax
    mov $6, %rdi
    lea wmsg(%rip), %rsi
    mov $1, %rdx
    int $0x80
    cmp $0, %rax
    jl fail

    mov $6, %rax
    lea b7(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $7, %rax
    jne fail
    mov $12, %rax
    mov $7, %rdi
    lea wmsg(%rip), %rsi
    mov $1, %rdx
    int $0x80
    cmp $0, %rax
    jl fail

    mov $6, %rax
    lea b8(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $8, %rax
    jne fail
    mov $12, %rax
    mov $8, %rdi
    lea wmsg(%rip), %rsi
    mov $1, %rdx
    int $0x80
    cmp $0, %rax
    jl fail

    mov $6, %rax
    lea b9(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $9, %rax
    jne fail
    mov $12, %rax
    mov $9, %rdi
    lea wmsg(%rip), %rsi
    mov $1, %rdx
    int $0x80
    cmp $0, %rax
    jl fail

    mov $6, %rax
    lea b10(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $10, %rax
    jne fail
    mov $12, %rax
    mov $10, %rdi
    lea wmsg(%rip), %rsi
    mov $1, %rdx
    int $0x80
    cmp $0, %rax
    jl fail

    /* Global pool is 20 (u_bi 10 + b1..b10 10). 11th open -> EMFILE (-11). */
    mov $6, %rax
    lea b11(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $-11, %rax
    jne fail

    /* Close fd 1 (b1) to free one global slot; retry b11 -> fd 1. */
    mov $8, %rax
    mov $1, %rdi
    int $0x80
    cmp $0, %rax
    jl fail
    mov $6, %rax
    lea b11(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $1, %rax
    jne fail
    mov $12, %rax
    mov $1, %rdi
    lea wmsg(%rip), %rsi
    mov $1, %rdx
    int $0x80
    cmp $0, %rax
    jl fail

    /* Close fd 1..10 (fd1 = b11, fd2..10 = b2..b10). */
    mov $1, %r14
3:
    mov $8, %rax
    mov %r14, %rdi
    int $0x80
    cmp $0, %rax
    jl fail
    inc %r14
    cmp $11, %r14
    jl 3b

    /* Wake u_bi. */
    mov $16, %rax
    mov $0, %rdi
    int $0x80
    cmp $0, %rax
    jl fail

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

b1: .ascii "b1.txt\0"
b2: .ascii "b2.txt\0"
b3: .ascii "b3.txt\0"
b4: .ascii "b4.txt\0"
b5: .ascii "b5.txt\0"
b6: .ascii "b6.txt\0"
b7: .ascii "b7.txt\0"
b8: .ascii "b8.txt\0"
b9: .ascii "b9.txt\0"
b10: .ascii "b10.txt\0"
b11: .ascii "b11.txt\0"
wmsg: .ascii "B"
done: .ascii "BJ: global budget done\n"
done_len = . - done
err: .ascii "BJ: FAIL global challenger\n"
err_len = . - err
