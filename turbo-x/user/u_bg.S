/* XHG Turbo X V1.21 — per-process fd quota + fd-number reuse.
 * Opens q.txt O_CREAT|O_WRONLY 16 times (fills the 16-slot table); the 17th
 * open must return EMFILE (-11). Then closes fd 3 and reopens, expecting the
 * freed slot to be reused as fd 3. Finally closes all fds and exits 0. */
.text
.globl _start
_start:
    /* Open q.txt 16 times; each must return fd 1..16 in order. */
    xor %r12, %r12              /* counter */
1:
    mov $6, %rax
    lea path(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    mov %rax, %r13
    inc %r12
    cmp %r12, %r13
    jne fail
    cmp $16, %r12
    jl 1b

    /* 17th open: table full -> EMFILE (-11). */
    mov $6, %rax
    lea path(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $-11, %rax
    jne fail

    /* Write one byte to fd 1 so q.txt owns a data sector for dmfs_verify. */
    mov $12, %rax
    mov $1, %rdi
    lea wmsg(%rip), %rsi
    mov $1, %rdx
    int $0x80
    cmp $0, %rax
    jl fail

    /* Close fd 3, then reopen: the freed slot must be reused as fd 3. */
    mov $8, %rax
    mov $3, %rdi
    int $0x80
    cmp $0, %rax
    jl fail

    mov $6, %rax
    lea path(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $3, %rax
    jne fail

    /* Close all fds 1..16. */
    mov $1, %r14
2:
    mov $8, %rax
    mov %r14, %rdi
    int $0x80
    cmp $0, %rax
    jl fail
    inc %r14
    cmp $17, %r14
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

path: .ascii "q.txt\0"
wmsg: .ascii "Q"
done: .ascii "BG: fd quota + reuse done\n"
done_len = . - done
err: .ascii "BG: FAIL quota\n"
err_len = . - err
