/* IDT skeleton and exception report path. */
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

    struct { u16 limit; u64 base; } __attribute__((packed)) idtr;
    idtr.limit = (u16)sizeof(idt) - 1;
    idtr.base = (u64)&idt;
    asm volatile("lidt %0" :: "m"(idtr));
}

void xhg_exception_handler(struct xhg_frame *frame)
{
    if (!frame)
        return;
    xhg_exit_code = (i32)frame->vector;
    console_puts("\n[XHG exception] vector=");
    /* Compact decimal output keeps this skeleton free of printf. */
    u64 v = frame->vector;
    i32 n = 0;
    if (v == 0) {
        console_putc('0');
    } else {
        char tmp[24];
        while (v) {
            tmp[n++] = (char)('0' + v % 10);
            v /= 10;
        }
        while (n > 0)
            console_putc(tmp[--n]);
    }
    console_puts(" error=");
    v = frame->error;
    n = 0;
    if (v == 0) {
        console_putc('0');
    } else {
        char tmp[24];
        while (v) {
            tmp[n++] = (char)('0' + v % 10);
            v /= 10;
        }
        while (n > 0)
            console_putc(tmp[--n]);
    }
    console_puts("\n");
}
