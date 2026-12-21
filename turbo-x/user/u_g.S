/* XHG Turbo X V1.10 — ring-3 blocking waiter.
 *
 * Waits on channel 7 (syscall 10) until u_h wakes it, then prints a resume
 * marker and exits 0. The kernel saves the syscall frame and resumes here
 * after WAIT returns.
 *
 *   wait(channel)      -> syscall 10
 *   write(2, msg, len)  -> syscall 2
 *   exit(0)             -> syscall 1
 */
.text
.globl _start
_start:
    mov $2, %rax            /* XHG_SYS_WRITE */
    mov $2, %rdi            /* fd = stderr */
    lea waiting(%rip), %rsi
    mov $waiting_len, %rdx
    int $0x80

    mov $10, %rax           /* XHG_SYS_WAIT */
    mov $7, %rdi            /* channel 7 */
    int $0x80

    mov $2, %rax            /* XHG_SYS_WRITE */
    mov $2, %rdi
    lea resumed(%rip), %rsi
    mov $resumed_len, %rdx
    int $0x80

    mov $1, %rax            /* XHG_SYS_EXIT */
    xor %rdi, %rdi
    int $0x80

waiting:
    .ascii "G: waiting on channel 7\n"
waiting_len = . - waiting
resumed:
    .ascii "G: resumed after wake\n"
resumed_len = . - resumed
