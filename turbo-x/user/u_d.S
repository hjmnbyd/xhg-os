/* XHG Turbo X V1.2 — ring-3 file reader demo.
 *
 * Opens "test.txt" O_RDONLY, reads it into a stack buffer via READ (7),
 * prints the bytes to the console, closes, then exits. Runs after u_c has
 * created the file in the shared kernel MFS.
 *
 *   open(path, 0) -> syscall 6
 *   read(fd, buf, len) -> syscall 7
 *   write(2, buf, n) -> syscall 2
 *   close(fd) -> syscall 8
 *   exit(0) -> syscall 1
 */
.text
.globl _start
_start:
    /* open("test.txt", O_RDONLY = 0) */
    mov $6, %rax
    lea path(%rip), %rdi
    xor %rsi, %rsi
    int $0x80
    cmp $0, %rax
    jl fail
    mov %rax, %r12              /* fd */

    /* read(fd, stack_buf, 64) */
    mov $7, %rax
    mov %r12, %rdi
    sub $64, %rsp
    mov %rsp, %rsi
    mov $64, %rdx
    int $0x80
    cmp $0, %rax
    jle fail
    mov %rax, %r13              /* n */

    /* write(2, buf, n) */
    mov $2, %rax
    mov $2, %rdi
    mov %rsp, %rsi
    mov %r13, %rdx
    int $0x80

    /* close(fd) */
    mov $8, %rax
    mov %r12, %rdi
    int $0x80

    /* console marker */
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

path:
    .ascii "test.txt\0"
done:
    .ascii "[u_d] read back\n"
done_len = . - done
err:
    .ascii "[u_d] open/read failed\n"
err_len = . - err
