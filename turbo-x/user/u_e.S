/* XHG Turbo X V1.4 — ring-3 fault probe.
 *
 * Deliberately reads a kernel-only page (0x4000000, kernel text) from ring 3.
 * The user PML4 copies kernel mappings with U/S=0, so this access raises #PF
 * (vector 14, U/S violation). The kernel must kill this process with a fault
 * code and keep scheduling the companion process, instead of halting the whole
 * system. If the read ever succeeds, the program prints a survival line and
 * exits 0 — that would mean isolation is broken.
 *
 *   write(2, msg, len) -> syscall 2
 *   exit(code)          -> syscall 1
 */
.text
.globl _start
_start:
    mov $0x4000000, %rax
    mov (%rax), %rax          /* ring-3 read of supervisor-only kernel page */

    /* Reached only if the read did not fault. */
    mov $2, %rax
    mov $2, %rdi
    lea survive(%rip), %rsi
    mov $survive_len, %rdx
    int $0x80

    mov $1, %rax
    xor %rdi, %rdi
    int $0x80

survive:
    .ascii "[u_e] survived kernel read - isolation broken!\n"
survive_len = . - survive
