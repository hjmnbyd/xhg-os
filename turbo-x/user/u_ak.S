/* XHG Turbo X V1.17 — destroy then reinit wake race.
 *
 * SEM_INIT(2,0); SEM_WAIT(2,0) blocks infinite. u_al destroys sem2 at tick 10
 * and u_ak resumes with XHG_EDESTROY (-10). It re-blocks on the fresh
 * incarnation via SEM_WAIT(2,0) (auto-init), then u_am re-initializes sem2
 * with 3 tokens at tick 15; the V1.17 wake-on-init path wakes u_ak with rax=0.
 * Prints AK: REINIT_WAKE and exits 0.
 */
.text
.globl _start
_start:
    mov $14, %rax           /* XHG_SYS_SEM_INIT */
    mov $2, %rdi            /* sem id 2 */
    xor %rsi, %rsi
    int $0x80

    mov $15, %rax           /* XHG_SYS_SEM_WAIT, infinite */
    mov $2, %rdi
    xor %rsi, %rsi
    int $0x80
    cmp $-10, %rax          /* XHG_EDESTROY */
    je reblock
    mov $2, %rax
    mov $2, %rdi
    lea faild(%rip), %rsi
    mov $faild_len, %rdx
    int $0x80
    mov $1, %rax
    mov $1, %rdi
    int $0x80

reblock:
    mov $15, %rax           /* re-block on the fresh incarnation */
    mov $2, %rdi
    xor %rsi, %rsi
    int $0x80
    cmp $0, %rax            /* woken by u_am's SEM_INIT(2,3) */
    je ok
    mov $2, %rax
    mov $2, %rdi
    lea failw(%rip), %rsi
    mov $failw_len, %rdx
    int $0x80
    mov $1, %rax
    mov $1, %rdi
    int $0x80

ok:
    mov $2, %rax
    mov $2, %rdi
    lea msg(%rip), %rsi
    mov $msg_len, %rdx
    int $0x80
    mov $1, %rax
    xor %rdi, %rdi
    int $0x80

msg:
    .ascii "AK: REINIT_WAKE\n"
msg_len = . - msg
faild:
    .ascii "AK: DESTROY_FAIL\n"
faild_len = . - faild
failw:
    .ascii "AK: REINIT_WAKE_FAIL\n"
failw_len = . - failw
