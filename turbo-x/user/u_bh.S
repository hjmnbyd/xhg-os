/* XHG Turbo X V1.22 — configurable per-process fd limit.
 * Query the default cap (16), lower it to 4, open 4 files; the 5th open must
 * return EMFILE (-11). Lowering the cap below the live count fails EINVAL
 * (-1). After closing one fd the cap can be lowered to 3, and a new open is
 * rejected; raising to 8 reopens successfully. A cap above VFS_MAX_FD (17)
 * returns ERANGE (-5). Finally close all fds and exit 0. */
.text
.globl _start
_start:
    /* 1. Query default limit: a1=0 -> 16. */
    mov $19, %rax
    xor %rdi, %rdi
    int $0x80
    cmp $16, %rax
    jne fail

    /* 2. Set limit 4; old cap must be 16. */
    mov $19, %rax
    mov $4, %rdi
    int $0x80
    cmp $16, %rax
    jne fail

    /* 3. Open l1..l4 (O_CREAT|O_WRONLY), expect fd 1..4; write one byte each. */
    mov $6, %rax
    lea l1(%rip), %rdi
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
    lea l2(%rip), %rdi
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
    lea l3(%rip), %rdi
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
    lea l4(%rip), %rdi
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

    /* 4. 5th open under cap 4 -> EMFILE (-11). */
    mov $6, %rax
    lea l5(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $-11, %rax
    jne fail

    /* 5. Lower cap to 3 while 4 fds open -> EINVAL (-1). */
    mov $19, %rax
    mov $3, %rdi
    int $0x80
    cmp $-1, %rax
    jne fail

    /* 6. Close fd 4, then set cap 3; old cap must be 4. */
    mov $8, %rax
    mov $4, %rdi
    int $0x80
    cmp $0, %rax
    jl fail
    mov $19, %rax
    mov $3, %rdi
    int $0x80
    cmp $4, %rax
    jne fail

    /* 7. Open under cap 3 with 3 live fds -> EMFILE (-11). */
    mov $6, %rax
    lea l5(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $-11, %rax
    jne fail

    /* 8. Raise cap to 8; old cap must be 3; open l5 -> fd 4. */
    mov $19, %rax
    mov $8, %rdi
    int $0x80
    cmp $3, %rax
    jne fail
    mov $6, %rax
    lea l5(%rip), %rdi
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

    /* 9. Query cap -> 8. */
    mov $19, %rax
    xor %rdi, %rdi
    int $0x80
    cmp $8, %rax
    jne fail

    /* 10. Set cap 17 (> VFS_MAX_FD 16) -> ERANGE (-5). */
    mov $19, %rax
    mov $17, %rdi
    int $0x80
    cmp $-5, %rax
    jne fail

    /* 11. Close fds 1..4. */
    mov $1, %r14
2:
    mov $8, %rax
    mov %r14, %rdi
    int $0x80
    cmp $0, %rax
    jl fail
    inc %r14
    cmp $5, %r14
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

l1: .ascii "l1.txt\0"
l2: .ascii "l2.txt\0"
l3: .ascii "l3.txt\0"
l4: .ascii "l4.txt\0"
l5: .ascii "l5.txt\0"
wmsg: .ascii "X"
done: .ascii "BH: fd limit set/query done\n"
done_len = . - done
err: .ascii "BH: FAIL fd limit\n"
err_len = . - err
