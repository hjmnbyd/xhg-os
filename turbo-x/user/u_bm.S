/* XHG Turbo X V1.26 — distinct-file global budget.
 *
 * The shell harness lowers the file budget to 12.
 * 1. Open a.txt..l.txt (12 distinct files) O_CREAT|O_WRONLY, keep all open;
 *    FILES syscall -> 12.
 * 2. Try m.txt (13th distinct file) -> EMFILE(-11).
 * 3. Reopen a.txt RDONLY twice (fd13, fd14); FILES still 12 (same file).
 * 4. Try m.txt again -> EMFILE.
 * 5. Close fd13/fd14, then close fd1..fd12; FILES -> 0.
 * 6. Open m.txt again -> fd1, write "X", close.
 *
 * Any mismatch jumps to fail; success prints "BM: files ok" and exits 0. */
.text
.globl _start
_start:
    /* Step 1: open a.txt..l.txt, keep all 12 fds open. */
    mov $1, %r12
loop_open:
    lea fbuf(%rip), %rdi
    mov %r12b, %al
    dec %al
    add $'a', %al
    mov %al, (%rdi)
    movb $'.', 1(%rdi)
    movb $'t', 2(%rdi)
    movb $'x', 3(%rdi)
    movb $'t', 4(%rdi)
    movb $0, 5(%rdi)

    mov $6, %rax
    lea fbuf(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp %r12, %rax
    jne fail

    /* Write one marker byte to this file. */
    mov $12, %rax
    mov %r12d, %edi
    lea mbyte(%rip), %rsi
    mov $1, %rdx
    int $0x80
    cmp $1, %rax
    jne fail

    inc %r12
    cmp $13, %r12
    jl loop_open

    /* FILES -> 12. */
    mov $22, %rax
    int $0x80
    cmp $12, %rax
    jne fail

    /* Step 2: 13th distinct file m.txt -> EMFILE(-11). */
    mov $6, %rax
    lea mpath(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $-11, %rax
    jne fail

    /* Step 3: reopen a.txt RDONLY -> fd13; FILES still 12. */
    mov $6, %rax
    lea apath(%rip), %rdi
    xor %rsi, %rsi
    int $0x80
    cmp $13, %rax
    jne fail
    mov $22, %rax
    int $0x80
    cmp $12, %rax
    jne fail

    /* Reopen a.txt again -> fd14; FILES still 12. */
    mov $6, %rax
    lea apath(%rip), %rdi
    xor %rsi, %rsi
    int $0x80
    cmp $14, %rax
    jne fail
    mov $22, %rax
    int $0x80
    cmp $12, %rax
    jne fail

    /* Step 4: m.txt still rejected. */
    mov $6, %rax
    lea mpath(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $-11, %rax
    jne fail

    /* Step 5: close fd13 and fd14. */
    mov $8, %rax
    mov $13, %rdi
    int $0x80
    cmp $0, %rax
    jl fail
    mov $8, %rax
    mov $14, %rdi
    int $0x80
    cmp $0, %rax
    jl fail

    /* Close fd1..fd12. */
    mov $1, %r12
loop_close:
    mov $8, %rax
    mov %r12d, %edi
    int $0x80
    cmp $0, %rax
    jl fail
    inc %r12
    cmp $13, %r12
    jl loop_close

    /* FILES -> 0. */
    mov $22, %rax
    int $0x80
    cmp $0, %rax
    jne fail

    /* Step 6: budget freed; open m.txt -> fd1, write X, close. */
    mov $6, %rax
    lea mpath(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $1, %rax
    jne fail
    mov $12, %rax
    mov $1, %rdi
    lea xbyte(%rip), %rsi
    mov $1, %rdx
    int $0x80
    cmp $1, %rax
    jne fail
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
fbuf:   .space 16
apath:  .ascii "a.txt\0"
mpath:  .ascii "m.txt\0"
mbyte:  .ascii "A"
xbyte:  .ascii "X"
done:   .ascii "BM: files ok\n"
done_len = . - done
err:    .ascii "BM: FAIL files\n"
err_len = . - err
