/* XHG Turbo X — PIT timer and IRQ0 tick.
 *
 * V0.7: program the 8253 PIT channel 0 at ~100 Hz, unmask IRQ0 on the master
 * PIC, and count ticks in timer_tick(). This is the timer foundation for
 * preemptive scheduling; V0.7 does not yet switch tasks on tick.
 */
#include "xhg.h"

#define PIT_CMD   0x43
#define PIT_CH0   0x40
#define PIC_MASTER_CMD 0x20
#define PIC_MASTER_DATA 0x21

static void outb(u16 port, u8 val)
{
    asm volatile("outb %0, %1" :: "a"(val), "d"(port));
}

static u8 inb(u16 port)
{
    u8 r;
    asm volatile("inb %1, %0" : "=a"(r) : "d"(port));
    return r;
}

void timer_init(void)
{
    /* PIT input clock 1193182 Hz; divisor for 100 Hz. */
    u16 div = (u16)(1193182 / 100);

    /* Channel 0, lobyte/hibyte, mode 3 (square wave), binary count. */
    outb(PIT_CMD, 0x36);
    outb(PIT_CH0, (u8)(div & 0xFF));
    outb(PIT_CH0, (u8)(div >> 8));

    /* Unmask IRQ0 (bit 0) on the master PIC. */
    u8 mask = inb(PIC_MASTER_DATA);
    mask &= (u8)~0x01;
    outb(PIC_MASTER_DATA, mask);

    /* Enable interrupts so IRQ0 fires. */
    asm volatile("sti");
}

/* Called from the IRQ0 stub (isr_32) on every tick. */
void timer_tick(void)
{
    xhg_ticks++;
    /* End of interrupt: acknowledge the master PIC. */
    outb(PIC_MASTER_CMD, 0x20);
}
