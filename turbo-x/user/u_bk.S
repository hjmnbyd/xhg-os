/* XHG Turbo X V1.24 — per-fd independent file offset.
 *
 * 1. Create off.txt, write "0123456789ABCDEF" (16 bytes), close.
 * 2. Open fd1 RDONLY; read 4 ("0123"), read 4 ("4567") — position advances.
 * 3. SEEK fd1 back to 0, read 4 ("0123").
 * 4. Open fd2 RDONLY; read 4 ("0123") from its own position; fd1 still at 4,
 *    so reading fd1 again yields "4567" — the two opens keep independent pos.
 * 5. Close both; reopen RDWR, SEEK to 4, overwrite with "XXXX", close.
 * 6. Reopen RDONLY, read 16 and check "0123XXXX89ABCDEF".
 *
 * Any syscall error or byte mismatch jumps to fail; success prints SEEK_OK
 * and exits 0. */
.text
.globl _start
_start:
    /* Create off.txt O_CREAT|O_WRONLY, expect fd 1. */
    mov $6, %rax
    lea path(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $1, %rax
    jne fail

    /* Write 16 bytes "0123456789ABCDEF". */
    mov $12, %rax
    mov $1, %rdi
    lea wmsg(%rip), %rsi
    mov $16, %rdx
    int $0x80
    cmp $16, %rax
    jne fail

    /* Close fd1. */
    mov $8, %rax
    mov $1, %rdi
    int $0x80
    cmp $0, %rax
    jl fail

    /* Reopen RDONLY, expect fd 1. */
    mov $6, %rax
    lea path(%rip), %rdi
    xor %rsi, %rsi
    int $0x80
    cmp $1, %rax
    jne fail

    /* Read 4 -> "0123" (0x33323130). */
    mov $7, %rax
    mov $1, %rdi
    lea buf(%rip), %rsi
    mov $4, %rdx
    int $0x80
    cmp $4, %rax
    jne fail
    lea buf(%rip), %rsi
    mov (%rsi), %eax
    cmp $0x33323130, %eax
    jne fail

    /* Read 4 -> "4567" (0x37363534), position advanced. */
    mov $7, %rax
    mov $1, %rdi
    lea buf(%rip), %rsi
    mov $4, %rdx
    int $0x80
    cmp $4, %rax
    jne fail
    lea buf(%rip), %rsi
    mov (%rsi), %eax
    cmp $0x37363534, %eax
    jne fail

    /* SEEK fd1 to 0 (SET), expect 0. */
    mov $20, %rax
    mov $1, %rdi
    xor %rsi, %rsi
    xor %rdx, %rdx
    int $0x80
    cmp $0, %rax
    jne fail

    /* Read 4 -> "0123" again. */
    mov $7, %rax
    mov $1, %rdi
    lea buf(%rip), %rsi
    mov $4, %rdx
    int $0x80
    cmp $4, %rax
    jne fail
    lea buf(%rip), %rsi
    mov (%rsi), %eax
    cmp $0x33323130, %eax
    jne fail

    /* Open a second fd RDONLY, expect fd 2. */
    mov $6, %rax
    lea path(%rip), %rdi
    xor %rsi, %rsi
    int $0x80
    cmp $2, %rax
    jne fail

    /* fd2 reads from its own position 0 -> "0123". */
    mov $7, %rax
    mov $2, %rdi
    lea buf(%rip), %rsi
    mov $4, %rdx
    int $0x80
    cmp $4, %rax
    jne fail
    lea buf(%rip), %rsi
    mov (%rsi), %eax
    cmp $0x33323130, %eax
    jne fail

    /* fd1 is still at offset 4 -> "4567", unaffected by fd2. */
    mov $7, %rax
    mov $1, %rdi
    lea buf(%rip), %rsi
    mov $4, %rdx
    int $0x80
    cmp $4, %rax
    jne fail
    lea buf(%rip), %rsi
    mov (%rsi), %eax
    cmp $0x37363534, %eax
    jne fail

    /* Close fd1 and fd2. */
    mov $8, %rax
    mov $1, %rdi
    int $0x80
    cmp $0, %rax
    jl fail
    mov $8, %rax
    mov $2, %rdi
    int $0x80
    cmp $0, %rax
    jl fail

    /* Reopen RDWR, expect fd 1. */
    mov $6, %rax
    lea path(%rip), %rdi
    mov $0x02, %rsi
    int $0x80
    cmp $1, %rax
    jne fail

    /* SEEK fd1 to 4 (SET), expect 4. */
    mov $20, %rax
    mov $1, %rdi
    mov $4, %rsi
    xor %rdx, %rdx
    int $0x80
    cmp $4, %rax
    jne fail

    /* Overwrite 4 bytes at offset 4 with "XXXX". */
    mov $12, %rax
    mov $1, %rdi
    lea xmsg(%rip), %rsi
    mov $4, %rdx
    int $0x80
    cmp $4, %rax
    jne fail

    /* Close fd1. */
    mov $8, %rax
    mov $1, %rdi
    int $0x80
    cmp $0, %rax
    jl fail

    /* Reopen RDONLY, expect fd 1, read all 16 bytes. */
    mov $6, %rax
    lea path(%rip), %rdi
    xor %rsi, %rsi
    int $0x80
    cmp $1, %rax
    jne fail

    mov $7, %rax
    mov $1, %rdi
    lea buf(%rip), %rsi
    mov $16, %rdx
    int $0x80
    cmp $16, %rax
    jne fail
    lea buf(%rip), %rsi
    mov (%rsi), %eax
    cmp $0x33323130, %eax        /* "0123" */
    jne fail
    mov 4(%rsi), %eax
    cmp $0x58585858, %eax        /* "XXXX" */
    jne fail
    mov 8(%rsi), %eax
    cmp $0x42413938, %eax        /* "89AB" */
    jne fail
    mov 12(%rsi), %eax
    cmp $0x46454443, %eax        /* "CDEF" */
    jne fail

    mov $8, %rax
    mov $1, %rdi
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

.data
buf:    .space 32
path:   .ascii "off.txt\0"
wmsg:   .ascii "0123456789ABCDEF"
xmsg:   .ascii "XXXX"
done:   .ascii "BK: seek ok\n"
done_len = . - done
err:    .ascii "BK: FAIL seek\n"
err_len = . - err
