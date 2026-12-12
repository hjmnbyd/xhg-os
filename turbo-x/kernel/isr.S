/* Interrupt/exception frame stub for Turbo X.
 * The common path saves the full 64-bit register set before calling the C
 * exception handler. Per-vector entry thunks are generated when the IDT gates
 * are connected to real device/exception vectors in a later milestone.
 */
.text
.extern xhg_exception_handler
.globl xhg_isr_common

xhg_isr_common:
    push %rax
    push %rbx
    push %rcx
    push %rdx
    push %rdi
    push %rsi
    push %rbp
    push %r8
    push %r9
    push %r10
    push %r11
    push %r12
    push %r13
    push %r14
    push %r15

    mov %rsp, %rdi
    call xhg_exception_handler

    pop %r15
    pop %r14
    pop %r13
    pop %r12
    pop %r11
    pop %r10
    pop %r9
    pop %r8
    pop %rbp
    pop %rsi
    pop %rdi
    pop %rdx
    pop %rcx
    pop %rbx
    pop %rax
    iretq
