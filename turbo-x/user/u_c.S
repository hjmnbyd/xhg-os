/* XHG Turbo X V1.2 — ring-3 file writer demo.
 *
 * Opens "test.txt" with O_CREAT|O_WRONLY, writes a message through the
 * FWRITE syscall (12), closes it, prints a confirmation, then exits.
 * The file lives in the kernel MFS and is shared with u_d.
 *
 *   open(path, flags) -> syscall 6
 *   fwrite(fd, buf, len) -> syscall 12
 *   close(fd) -> syscall 8
 *   write(2, msg, len) -> syscall 2
 *   exit(0) -> syscall 1
 */
.text
.globl _start
_start:
    /* open("test.txt", O_CREAT|O_WRONLY = 0x41) */
    mov $6, %rax
    lea path(%rip), %rdi
    mov $0x41, %rsi
    int $0x80
    cmp $0, %rax
    jl fail
    mov %rax, %r12              /* fd */

    /* fwrite(fd, msg, msg_len) */
    mov $12, %rax
    mov %r12, %rdi
    lea msg(%rip), %rsi
    mov $msg_len, %rdx
    int $0x80
    cmp $0, %rax
    jl fail

    /* close(fd) */
    mov $8, %rax
    mov %r12, %rdi
    int $0x80

    /* console confirmation */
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
msg:
    .ascii "XHG file write OK\n"
msg_len = . - msg
done:
    .ascii "[u_c] wrote test.txt\n"
done_len = . - done
err:
    .ascii "[u_c] open/write failed\n"
err_len = . - err
