/* XHG Turbo X V1.25 — same-file multi-open refcount.
 *
 * 1. Create r.txt, write "REFTEST!!" (10 bytes), close.
 * 2. Open r.txt RDONLY twice (fd1, fd2); FDREF both -> 2.
 * 3. Read 4 bytes from each (independent positions) -> "REFT".
 * 4. Close fd1; FDREF fd2 -> 1. Close fd2.
 * 5. Create s.txt, write "S", close; reopen s.txt; FDREF -> 1.
 *
 * Any syscall error or refcount mismatch jumps to fail; success prints
 * BL: ref ok and exits 0. */
.text
.globl _start
_start:
    /* Create r.txt O_CREAT|O_WRONLY, expect fd 1. */
    mov $6, %rax
    lea rpath(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $1, %rax
    jne fail

    /* Write "REFTEST!!" (10 bytes). */
    mov $12, %rax
    mov $1, %rdi
    lea wmsg(%rip), %rsi
    mov $10, %rdx
    int $0x80
    cmp $10, %rax
    jne fail

    /* Close fd1. */
    mov $8, %rax
    mov $1, %rdi
    int $0x80
    cmp $0, %rax
    jl fail

    /* Open r.txt RDONLY -> fd1. */
    mov $6, %rax
    lea rpath(%rip), %rdi
    xor %rsi, %rsi
    int $0x80
    cmp $1, %rax
    jne fail

    /* Open r.txt RDONLY again -> fd2. */
    mov $6, %rax
    lea rpath(%rip), %rdi
    xor %rsi, %rsi
    int $0x80
    cmp $2, %rax
    jne fail

    /* FDREF fd1 -> expect 2. */
    mov $21, %rax
    mov $1, %rdi
    int $0x80
    cmp $2, %rax
    jne fail

    /* FDREF fd2 -> expect 2. */
    mov $21, %rax
    mov $2, %rdi
    int $0x80
    cmp $2, %rax
    jne fail

    /* Read fd1 4 bytes -> "REFT" (0x54464552). */
    mov $7, %rax
    mov $1, %rdi
    lea buf(%rip), %rsi
    mov $4, %rdx
    int $0x80
    cmp $4, %rax
    jne fail
    lea buf(%rip), %rsi
    mov (%rsi), %eax
    cmp $0x54464552, %eax
    jne fail

    /* Read fd2 4 bytes -> "REFT" (independent position). */
    mov $7, %rax
    mov $2, %rdi
    lea buf(%rip), %rsi
    mov $4, %rdx
    int $0x80
    cmp $4, %rax
    jne fail
    lea buf(%rip), %rsi
    mov (%rsi), %eax
    cmp $0x54464552, %eax
    jne fail

    /* Close fd1; fd2 still open -> refcount 1. */
    mov $8, %rax
    mov $1, %rdi
    int $0x80
    cmp $0, %rax
    jl fail

    /* FDREF fd2 -> expect 1. */
    mov $21, %rax
    mov $2, %rdi
    int $0x80
    cmp $1, %rax
    jne fail

    /* Close fd2. */
    mov $8, %rax
    mov $2, %rdi
    int $0x80
    cmp $0, %rax
    jl fail

    /* Create s.txt O_CREAT|O_WRONLY -> fd1. */
    mov $6, %rax
    lea spath(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $1, %rax
    jne fail

    /* Write "S". */
    mov $12, %rax
    mov $1, %rdi
    lea smsg(%rip), %rsi
    mov $1, %rdx
    int $0x80
    cmp $1, %rax
    jne fail

    /* Close fd1. */
    mov $8, %rax
    mov $1, %rdi
    int $0x80
    cmp $0, %rax
    jl fail

    /* Reopen s.txt RDONLY -> fd1; refcount 1. */
    mov $6, %rax
    lea spath(%rip), %rdi
    xor %rsi, %rsi
    int $0x80
    cmp $1, %rax
    jne fail

    mov $21, %rax
    mov $1, %rdi
    int $0x80
    cmp $1, %rax
    jne fail

    /* Close fd1. */
    mov $8, %rax
    mov $1, %rdi
    int $0x80
    cmp $0, %rax
    jl fail

    /* Success. */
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

.data
buf:    .space 32
rpath:  .ascii "r.txt\0"
spath:  .ascii "s.txt\0"
wmsg:   .ascii "REFTEST!!!"
smsg:   .ascii "S"
done:   .ascii "BL: ref ok\n"
done_len = . - done
err:    .ascii "BL: FAIL ref\n"
err_len = . - err
