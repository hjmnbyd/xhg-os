/* XHG Turbo X — cooperative context switch.
 *
 * void xhg_switch(u64 *old_rsp, u64 new_rsp);
 *   rdi = pointer to the old task's saved rsp slot
 *   rsi = new task's saved rsp
 *
 * We save only the callee-saved registers (rbx, rbp, r12-r15); the caller
 * (task_schedule) keeps its own registers live across the call. The new stack
 * was built by task_create with the same frame layout:
 *   low -> high: r15, r14, r13, r12, rbp, rbx, return address
 */
.text
.globl xhg_switch
xhg_switch:
    push %rbx
    push %rbp
    push %r12
    push %r13
    push %r14
    push %r15

    mov %rsp, (%rdi)      /* save old rsp into old task's slot */
    mov %rsi, %rsp        /* load new task's stack */

    pop %r15
    pop %r14
    pop %r13
    pop %r12
    pop %rbp
    pop %rbx
    ret
