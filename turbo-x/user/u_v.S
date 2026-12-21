/* XHG Turbo X V1.13 — multi-token init.
 *
 * SEM_INIT(0, 3) creates semaphore 0 with three tokens, prints V: INIT3, exits 0.
 */
.text
.globl _start
_start:
    mov $14, %rax           /* XHG_SYS_SEM_INIT */
    mov $0, %rdi            /* sem id 0 */
    mov $3, %rsi            /* initial token count 3 */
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
    .ascii "V: INIT3\n"
init_len = . - init
