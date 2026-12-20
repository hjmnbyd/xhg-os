/* XHG Turbo X — full-frame context switch.
 *
 * V0.8 unifies cooperative and preemptive switching on the same interrupt
 * frame layout used by the IRQ common in isr.S:
 *
 *   low -> high: r15..rax, vector, error, rip, cs, rflags, rsp, ss
 *
 * void xhg_switch_full(u64 *old_rsp, u64 new_rsp);
 *   rdi = pointer to the old task's saved rsp slot
 *   rsi = new task's saved rsp
 *
 * The caller (task_schedule) runs in C context. We save all general registers
 * and build a synthetic interrupt frame whose rip is the return address into
 * the C caller, then swap stacks and resume with iretq. The resumed task
 * returns to its own C call site as if xhg_switch_full had returned.
 */
.text
.globl xhg_switch_full
xhg_switch_full:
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

    /* The C return address sits just above the 15 saved registers. */
    mov 15*8(%rsp), %rax

    push $0                 /* vector */
    push $0                 /* error */
    push %rax               /* rip = return address */
    push $0x08              /* cs = kernel code segment */
    push $0x202             /* rflags: IF set */
    push $0                 /* rsp (same-CPL, ignored by iretq) */
    push $0x10              /* ss = kernel data segment */

    mov %rsp, (%rdi)        /* save old frame pointer into old_rsp */
    mov %rsi, %rsp          /* load new task's frame */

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
    add $16, %rsp           /* skip vector + error */
    iretq

/* V1.1: enter the first user process. rdi = pointer to a saved ring-3 frame
 * (r15..rax, vector, error, rip, cs, rflags, rsp, ss). Load it onto the stack,
 * restore CR3 to the target user PML4 (V1.8) and iretq into ring 3. */
.globl xhg_iretq_frame
xhg_iretq_frame:
    mov %rdi, %rsp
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
    /* Preserve the restored user rax across the CR3 load. */
    push %rax
    mov xhg_return_cr3(%rip), %rax
    mov %rax, %cr3
    pop %rax
    iretq
