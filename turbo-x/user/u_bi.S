/* XHG Turbo X V1.23 — system-wide fd budget, holder process.
 * SEM_INIT(0,0), open a1..a10 (10 fds, write one byte each), then block on
 * sem0 until u_bj posts. After wake, close a1..a10 and exit 0. u_bj holds
 * the other 10 fds, so the global pool reaches VFS_GLOBAL_FD_MAX (20). */
.text
.globl _start
_start:
    /* SEM_INIT(0, 0) = done signal; SEM_INIT(1, 0) = ready signal. */
    mov $14, %rax
    mov $0, %rdi
    xor %rsi, %rsi
    int $0x80
    cmp $0, %rax
    jl fail
    mov $14, %rax
    mov $1, %rdi
    xor %rsi, %rsi
    int $0x80
    cmp $0, %rax
    jl fail

    /* Open a1..a10 (O_CREAT|O_WRONLY), expect fd 1..10, write 'A' each. */
    mov $6, %rax
    lea a1(%rip), %rdi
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
    lea a2(%rip), %rdi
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
    lea a3(%rip), %rdi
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
    lea a4(%rip), %rdi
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
    lea a5(%rip), %rdi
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
    lea a6(%rip), %rdi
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
    lea a7(%rip), %rdi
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
    lea a8(%rip), %rdi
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
    lea a9(%rip), %rdi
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
    lea a10(%rip), %rdi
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

    /* Signal u_bj that the holder holds 10 fds, then block on sem0. */
    mov $16, %rax
    mov $1, %rdi
    int $0x80
    cmp $0, %rax
    jl fail

    /* Block until u_bj posts sem0 (200-tick timeout). */
    mov $15, %rax
    mov $0, %rdi
    mov $200, %rsi
    int $0x80
    cmp $0, %rax
    jne fail

    /* Close a1..a10. */
    mov $1, %r14
2:
    mov $8, %rax
    mov %r14, %rdi
    int $0x80
    cmp $0, %rax
    jl fail
    inc %r14
    cmp $11, %r14
    jl 2b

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

a1: .ascii "a1.txt\0"
a2: .ascii "a2.txt\0"
a3: .ascii "a3.txt\0"
a4: .ascii "a4.txt\0"
a5: .ascii "a5.txt\0"
a6: .ascii "a6.txt\0"
a7: .ascii "a7.txt\0"
a8: .ascii "a8.txt\0"
a9: .ascii "a9.txt\0"
a10: .ascii "a10.txt\0"
wmsg: .ascii "A"
done: .ascii "BI: holder done\n"
done_len = . - done
err: .ascii "BI: FAIL global holder\n"
err_len = . - err
