/* XHG Turbo X V1.19 — fd-lock stress AT.
 * Opens p1.txt O_CREAT|O_WRONLY, yields to interleave, writes a fixed 64-byte
 * 'A' payload, closes, reopens O_RDONLY, reads back into a stack buffer, closes
 * and exits 0. Kernel verify reads the file back against the seed. */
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

    /* yield after open: let another process allocate before we write */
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

    /* reopen O_RDONLY and read back */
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

path: .ascii "p1.txt\0"
msg: .ascii "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
done: .ascii "AT: p1.txt done\n"
done_len = . - done
err: .ascii "AT: FAIL p1.txt\n"
err_len = . - err
