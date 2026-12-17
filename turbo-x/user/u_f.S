/* XHG Turbo X V1.7 — ring-3 disk persistence demo.
 *
 * Opens "persist.txt" with O_CREAT|O_WRONLY, writes a message through the
 * FWRITE syscall (12), closes it, then reopens O_RDONLY, reads it back into
 * a stack buffer, prints the bytes to the console, closes and exits.
 * When the disk MFS is mounted (XHG_AUTO_DISK_USER), the file lands on the
 * ATA disk and survives a reboot; the verify image reads it back.
 *
 *   open(path, flags) -> syscall 6
 *   fwrite(fd, buf, len) -> syscall 12
 *   read(fd, buf, len) -> syscall 7
 *   write(2, buf, len) -> syscall 2
 *   close(fd) -> syscall 8
 *   exit(0) -> syscall 1
 */
.text
.globl _start
_start:
    /* open("persist.txt", O_CREAT|O_WRONLY = 0x41) */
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

    /* reopen O_RDONLY */
    mov $6, %rax
    lea path(%rip), %rdi
    xor %rsi, %rsi
    int $0x80
    cmp $0, %rax
    jl fail
    mov %rax, %r12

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
    .ascii "persist.txt\0"
msg:
    .ascii "XHG disk persist OK\n"
msg_len = . - msg
done:
    .ascii "[u_f] disk write/readback done\n"
done_len = . - done
err:
    .ascii "[u_f] disk open/write/read failed\n"
err_len = . - err
