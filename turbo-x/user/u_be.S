/* XHG Turbo X V1.20 — per-process fd isolation BE.
 * Opens e.txt O_CREAT|O_WRONLY, asserts fd==1, writes 32 'E' bytes, then
 * probes invalid fd 99: CLOSE(99) and READ(99) must both return EINVAL
 * (negative), then closes fd 1 and exits 0. */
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
    mov $32, %rdx
    int $0x80
    cmp $0, %rax
    jl fail

    /* CLOSE(99): invalid fd in this process's table -> EINVAL (-1) */
    mov $8, %rax
    mov $99, %rdi
    int $0x80
    cmp $0, %rax
    jge fail

    /* READ(99, buf, 64): invalid fd -> EINVAL (-1) */
    sub $64, %rsp
    mov $7, %rax
    mov $99, %rdi
    mov %rsp, %rsi
    mov $64, %rdx
    int $0x80
    cmp $0, %rax
    jge fail
    add $64, %rsp

    /* close the real fd 1 */
    mov $8, %rax
    mov %r12, %rdi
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

path: .ascii "e.txt\0"
msg: .ascii "EEEEEEEEEEEEEEEEEEEEEEEEEEEEEEEE"
done: .ascii "BE: e.txt invalid-fd probe done\n"
done_len = . - done
err: .ascii "BE: FAIL e.txt\n"
err_len = . - err
