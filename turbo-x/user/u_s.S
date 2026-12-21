/* XHG Turbo X V1.12 — semaphore poster + tick companion.
 *
 * Spins on ticks until 30, then SEM_POST(0) to wake u_r (the oldest waiter),
 * prints S: POST, and keeps yielding until tick 60 so the scheduler stays
 * alive while u_t's 40-tick semaphore timeout expires. Exits 0 at tick 60.
 */
.text
.globl _start
_start:
    mov $5, %rax            /* XHG_SYS_TICKS */
    int $0x80
    cmp $30, %rax
    jge post

    mov $4, %rax            /* XHG_SYS_YIELD */
    int $0x80
    jmp _start

post:
    mov $16, %rax           /* XHG_SYS_SEM_POST */
    mov $0, %rdi            /* sem id 0 */
    int $0x80

    mov $2, %rax
    mov $2, %rdi
    lea msg(%rip), %rsi
    mov $msg_len, %rdx
    int $0x80

keep:
    mov $5, %rax            /* XHG_SYS_TICKS */
    int $0x80
    cmp $60, %rax
    jge done

    mov $4, %rax            /* XHG_SYS_YIELD */
    int $0x80
    jmp keep

done:
    mov $1, %rax
    xor %rdi, %rdi
    int $0x80

msg:
    .ascii "S: POST\n"
msg_len = . - msg
