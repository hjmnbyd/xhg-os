/* XHG Turbo X — exception entry stubs and common frame save.
 *
 * Stack layout after the thunk (low -> high):
 *   r15..rax (saved by common), vector, error, rip, cs, rflags, ss
 * This matches struct xhg_frame in xhg.h.
 *
 * Error-code vectors (8,10,11,12,13,14,17) have the CPU push the error code;
 * the thunk only pushes the vector. Other vectors push a dummy error.
 */
.text
.extern xhg_exception_handler
.extern pml4
.extern xhg_return_cr3

/* V1.8: traps run in the user PML4. The kernel image, IDT/GDT/TSS and low
 * memory are mapped supervisor-only (U/S=0) in the user PML4, so the C handler
 * can run and reach user buffers, while ring-3 cannot read kernel memory.
 * No CR3 switch on entry; on exit we restore the target process's PML4 so a
 * context switch resumes the next process in its own address space. */
.macro XHG_EXIT_RESTORE
    /* Preserve the restored rax: the CR3 load clobbers it. */
    push %rax
    mov xhg_return_cr3(%rip), %rax
    test %rax, %rax
    jz 1f
    mov %rax, %cr3
1:
    pop %rax
.endm

/* V1.9: on trap entry switch CR3 to the real kernel PML4 so the C handler runs
 * in the kernel address space; the epilogue restores the target user PML4.
 * The stub code and kernel stack live in low memory, identity-mapped in the
 * kernel PML4, so execution continues after the load. */
.macro XHG_ENTRY_KERNEL_CR3
    push %rax
    mov $pml4, %rax
    mov %rax, %cr3
    pop %rax
.endm

.macro ISR_NOERR vec
.globl isr_\vec
isr_\vec:
    push $0
    push $\vec
    jmp xhg_isr_common
.endm

.macro ISR_ERR vec
.globl isr_\vec
isr_\vec:
    push $\vec
    jmp xhg_isr_common
.endm

ISR_NOERR 0    /* #DE divide error */
ISR_NOERR 1    /* #DB debug */
ISR_NOERR 2    /* NMI */
ISR_NOERR 3    /* #BP breakpoint */
ISR_NOERR 4    /* #OF overflow */
ISR_NOERR 5    /* #BR bound range */
ISR_NOERR 6    /* #UD invalid opcode */
ISR_NOERR 7    /* #NM device not available */
ISR_ERR   8    /* #DF double fault */
ISR_NOERR 9    /* #TS? reserved (no vector 9 in x86-64) */
ISR_ERR   10   /* #TS invalid TSS */
ISR_ERR   11   /* #NP segment not present */
ISR_ERR   12   /* #SS stack segment */
ISR_ERR   13   /* #GP general protection */
ISR_ERR   14   /* #PF page fault */
ISR_NOERR 15   /* reserved */
ISR_NOERR 16   /* #MF x87 floating point */
ISR_ERR   17   /* #AC alignment check */
ISR_NOERR 18   /* #MC machine check */
ISR_NOERR 19   /* #XM SIMD floating point */
ISR_NOERR 20   /* #VE virtualization exception */

.globl xhg_isr_common
xhg_isr_common:
    push %r15
    push %r14
    push %r13
    push %r12
    push %r11
    push %r10
    push %r9
    push %r8
    push %rbp
    push %rsi
    push %rdi
    push %rdx
    push %rcx
    push %rbx
    push %rax

    mov %rsp, %rdi
    XHG_ENTRY_KERNEL_CR3
    call xhg_exception_handler

    /* V1.4: a contained ring-3 fault returns the next user process frame;
     * switch stacks before restoring so iretq resumes that process. */
    test %rax, %rax
    jz .exc_no_switch
    mov %rax, %rsp
.exc_no_switch:
    pop %rax
    pop %rbx
    pop %rcx
    pop %rdx
    pop %rdi
    pop %rsi
    pop %rbp
    pop %r8
    pop %r9
    pop %r10
    pop %r11
    pop %r12
    pop %r13
    pop %r14
    pop %r15
    add $16, %rsp          /* skip vector + error */
    XHG_EXIT_RESTORE
    iretq

/* IRQ0 (PIT timer). The CPU does not push an error code, so push a dummy.
 * The IRQ common saves the full frame, calls irq_tick_handler (tick count,
 * EOI, and preemptive scheduling). If the handler returns a non-zero new
 * frame pointer, we swap stacks before restoring so the iretq resumes the
 * next task; otherwise we return to the interrupted task. */
.globl isr_32
isr_32:
    push $0
    push $32
    jmp xhg_irq_common

.globl xhg_irq_common
xhg_irq_common:
    push %r15
    push %r14
    push %r13
    push %r12
    push %r11
    push %r10
    push %r9
    push %r8
    push %rbp
    push %rsi
    push %rdi
    push %rdx
    push %rcx
    push %rbx
    push %rax

    mov %rsp, %rdi
    XHG_ENTRY_KERNEL_CR3
    call irq_tick_handler

    test %rax, %rax
    jz .irq_no_switch
    mov %rax, %rsp         /* switch to the next task's saved frame */
.irq_no_switch:
    pop %rax
    pop %rbx
    pop %rcx
    pop %rdx
    pop %rdi
    pop %rsi
    pop %rbp
    pop %r8
    pop %r9
    pop %r10
    pop %r11
    pop %r12
    pop %r13
    pop %r14
    pop %r15
    add $16, %rsp          /* skip vector + error */
    XHG_EXIT_RESTORE
    iretq

/* V1.0: int 0x80 native syscall gate (DPL=3). Saves the full frame, calls
 * xhg_syscall_entry (which extracts args from the frame and writes the result
 * back into rax). If the user program called exit, user_exited is set and we
 * halt instead of returning to ring 3; otherwise iretq back to user. */
.globl isr_80
isr_80:
    push $0
    push $0x80
    jmp xhg_syscall_common

.globl xhg_syscall_common
xhg_syscall_common:
    push %r15
    push %r14
    push %r13
    push %r12
    push %r11
    push %r10
    push %r9
    push %r8
    push %rbp
    push %rsi
    push %rdi
    push %rdx
    push %rcx
    push %rbx
    push %rax

    mov %rsp, %rdi
    XHG_ENTRY_KERNEL_CR3
    call xhg_syscall_entry

    /* xhg_syscall_entry returns the next frame pointer in rax (0 = stay).
     * If non-zero, switch the stack to the next user process's saved frame
     * before restoring; the iretq then resumes that process in ring 3. */
    test %rax, %rax
    jz .sysret80
    mov %rax, %rsp

.sysret80:
    /* Check exit: when no further user process remains, halt instead of
     * returning to the exited context. */
    movq user_exited(%rip), %rax
    test %rax, %rax
    jz .sysret80_pop
    call user_exit_halt

.sysret80_pop:
    pop %rax
    pop %rbx
    pop %rcx
    pop %rdx
    pop %rdi
    pop %rsi
    pop %rbp
    pop %r8
    pop %r9
    pop %r10
    pop %r11
    pop %r12
    pop %r13
    pop %r14
    pop %r15
    add $16, %rsp          /* skip vector + error */
    XHG_EXIT_RESTORE
    iretq
