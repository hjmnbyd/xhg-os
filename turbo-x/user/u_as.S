/* XHG Turbo X V1.18 — concurrent disk writer AS.
 * Opens c6.txt with O_CREAT|O_WRONLY, yields after open to interleave, writes a
 * fixed 300-byte payload of 'F' bytes, closes, prints marker, exits 0. */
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

    /* yield after open: let another writer create its file before we write */
    mov $4, %rax
    int $0x80

    mov $12, %rax
    mov %r12, %rdi
    lea msg(%rip), %rsi
    mov $300, %rdx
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

path: .ascii "c6.txt\0"
msg: .ascii "FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF"
msg_len = . - msg
done: .ascii "AS: WROTE c6.txt\n"
done_len = . - done
err: .ascii "AS: FAIL c6.txt\n"
err_len = . - err
