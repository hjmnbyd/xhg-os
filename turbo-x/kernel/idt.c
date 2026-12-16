/* IDT skeleton and exception report path.
 * V0.5: gates for vectors 0-20 are registered to the isr_* thunks in isr.S. */
#include "xhg.h"

struct idt_entry {
    u16 offset_low;
    u16 selector;
    u8  ist;
    u8  access;
    u16 offset_mid;
    u32 offset_high;
    u32 reserved;
};

static struct idt_entry idt[256];

/* Per-vector thunks generated in isr.S. */
extern void isr_0(void);
extern void isr_1(void);
extern void isr_2(void);
extern void isr_3(void);
extern void isr_4(void);
extern void isr_5(void);
extern void isr_6(void);
extern void isr_7(void);
extern void isr_8(void);
extern void isr_9(void);
extern void isr_10(void);
extern void isr_11(void);
extern void isr_12(void);
extern void isr_13(void);
extern void isr_14(void);
extern void isr_15(void);
extern void isr_16(void);
extern void isr_17(void);
extern void isr_18(void);
extern void isr_19(void);
extern void isr_20(void);
extern void isr_32(void);
extern void isr_80(void);

void idt_set_gate(u32 vector, void *handler, u8 dpl)
{
    u64 addr = (u64)handler;
    idt[vector].offset_low = (u16)addr;
    idt[vector].selector = 0x08;
    idt[vector].ist = 0;
    idt[vector].access = (u8)(0x80 | (dpl << 5) | 0x0E);
    idt[vector].offset_mid = (u16)(addr >> 16);
    idt[vector].offset_high = (u32)(addr >> 32);
    idt[vector].reserved = 0;
}

void idt_init(void)
{
    for (u32 i = 0; i < 256; i++) {
        idt[i].offset_low = 0;
        idt[i].selector = 0;
        idt[i].ist = 0;
        idt[i].access = 0;
        idt[i].offset_mid = 0;
        idt[i].offset_high = 0;
        idt[i].reserved = 0;
    }

    /* Exception gates: kernel DPL 0. */
    idt_set_gate(0,  isr_0,  0);
    idt_set_gate(1,  isr_1,  0);
    idt_set_gate(2,  isr_2,  0);
    idt_set_gate(3,  isr_3,  0);
    idt_set_gate(4,  isr_4,  0);
    idt_set_gate(5,  isr_5,  0);
    idt_set_gate(6,  isr_6,  0);
    idt_set_gate(7,  isr_7,  0);
    idt_set_gate(8,  isr_8,  0);
    idt_set_gate(9,  isr_9,  0);
    idt_set_gate(10, isr_10, 0);
    idt_set_gate(11, isr_11, 0);
    idt_set_gate(12, isr_12, 0);
    idt_set_gate(13, isr_13, 0);
    idt_set_gate(14, isr_14, 0);
    idt_set_gate(15, isr_15, 0);
    idt_set_gate(16, isr_16, 0);
    idt_set_gate(17, isr_17, 0);
    idt_set_gate(18, isr_18, 0);
    idt_set_gate(19, isr_19, 0);
    idt_set_gate(20, isr_20, 0);

    /* IRQ0: PIT timer tick (vector 32). */
    idt_set_gate(32, isr_32, 0);

    /* V1.0: int 0x80 native syscall gate, DPL=3 so ring-3 can invoke it. */
    idt_set_gate(0x80, isr_80, 3);

    struct { u16 limit; u64 base; } __attribute__((packed)) idtr;
    idtr.limit = (u16)sizeof(idt) - 1;
    idtr.base = (u64)&idt;
    asm volatile("lidt %0" :: "m"(idtr));
}

/* Compact decimal/hex output keeps this skeleton free of printf. */
static void exc_print_dec(u64 v)
{
    char tmp[24];
    i32 n = 0;
    if (v == 0) {
        console_putc('0');
        return;
    }
    while (v) {
        tmp[n++] = (char)('0' + v % 10);
        v /= 10;
    }
    while (n > 0)
        console_putc(tmp[--n]);
}

static void exc_print_hex(u64 v)
{
    char tmp[24];
    i32 n = 0;
    if (v == 0) {
        console_putc('0');
        return;
    }
    while (v) {
        tmp[n++] = "0123456789abcdef"[v & 0xF];
        v >>= 4;
    }
    while (n > 0)
        console_putc(tmp[--n]);
}

/* V1.4: exception entry. Returns the next user process frame to switch to
 * (non-zero) when a ring-3 fault was contained; 0 means halt/stay. */
u64 xhg_exception_handler(struct xhg_frame *frame)
{
    if (!frame)
        return 0;

    /* Ring-3 fault containment: a user process that touches kernel memory or
     * executes a bad instruction is killed with a fault code and the scheduler
     * switches to the next READY process; the kernel keeps running. */
    if ((frame->cs & 3) == 3 && uproc_is_running()) {
        console_puts("\n[XHG user fault] vector=");
        exc_print_dec(frame->vector);
        console_puts(" error=");
        exc_print_dec(frame->error);
        console_puts(" rip=");
        exc_print_hex(frame->rip);
        console_puts("\n");

        i32 code = 0x100 + (i32)frame->vector;
        xhg_exit_code = code;
        u64 next = uproc_exit(code);
        if (next)
            return next;
        /* No process left: halt via the shared exit path. */
        user_exit_halt();
        return 0;
    }

    /* Kernel fault: fatal, halt instead of returning into a faulting context. */
    xhg_exit_code = (i32)frame->vector;
    console_puts("\n[XHG exception] vector=");
    exc_print_dec(frame->vector);
    console_puts(" error=");
    exc_print_dec(frame->error);
    console_puts("\n");

    for (;;)
        asm volatile("hlt");
    return 0;
}
