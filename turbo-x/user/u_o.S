/* XHG Turbo X V1.12 — semaphore init.
 *
 * SEM_INIT(0, 2) creates semaphore 0 with two tokens, prints O: INIT2, exits 0.
 *
 *   sem_init(id, initial) -> syscall 14
 *   write(2, msg, len)     -> syscall 2
 *   exit(0)                -> syscall 1
 */
.text
.globl _start
_start:
    mov $14, %rax           /* XHG_SYS_SEM_INIT */
    mov $0, %rdi            /* sem id 0 */
    mov $2, %rsi            /* initial token count 2 */
    int $0x80

    mov $2, %rax
    mov $2, %rdi
    lea init(%rip), %rsi
    mov $init_len, %rdx
    int $0x80

    mov $1, %rax
    xor %rdi, %rdi
    int $0x80

init:
    .ascii "O: INIT2\n"
init_len = . - init
