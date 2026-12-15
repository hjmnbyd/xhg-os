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

void timer_init(void)
{
    /* Remap the PIC so IRQ0..IRQ7 land on vectors 0x20..0x27 (and slave
     * 0x28..0x2F). Without this, BIOS default maps IRQ0 to vector 0x08, which
     * is the #DF exception gate, and the IRQ0 gate at vector 32 never fires. */
    outb(0x20, 0x11);  /* ICW1 master: init, edge, cascade */
    outb(0x21, 0x20);  /* ICW2 master vector base 0x20 */
    outb(0x21, 0x04);  /* ICW3 master: slave on IRQ2 */
    outb(0x21, 0x01);  /* ICW4: 8086 mode */
    outb(0xA0, 0x11);  /* ICW1 slave */
    outb(0xA1, 0x28);  /* ICW2 slave vector base 0x28 */
    outb(0xA1, 0x02);  /* ICW3 slave: cascade to master IRQ2 */
    outb(0xA1, 0x01);  /* ICW4: 8086 mode */

    /* PIT input clock 1193182 Hz; divisor for 100 Hz. */
    u16 div = (u16)(1193182 / 100);

    /* Channel 0, lobyte/hibyte, mode 3 (square wave), binary count. */
    outb(PIT_CMD, 0x36);
    outb(PIT_CH0, (u8)(div & 0xFF));
    outb(PIT_CH0, (u8)(div >> 8));

    /* Unmask IRQ0 (bit 0) on the master PIC; mask everything else. */
    outb(PIC_MASTER_DATA, 0xFE);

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
