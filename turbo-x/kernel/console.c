/* XHG Turbo X — early VGA text console + COM1 serial mirror.
 * The bootloader/long-mode environment maps the standard VGA text buffer at
 * 0xB8000. V0.9 mirrors every character to COM1 (0x3F8) so QEMU -serial can
 * capture the boot log for regression.
 */
#include "xhg.h"

#define VGA_BUFFER ((volatile u16 *)0xB8000)
#define VGA_COLS   80
#define VGA_ROWS   25
#define VGA_CELLS  (VGA_COLS * VGA_ROWS)

#define COM1_PORT 0x3F8
#define COM1_LSR  0x3FD

static int  cur_row;
static int  cur_col;
static u8   cur_color = 0x0F; /* light gray on black */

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

/* 115200 8N1 on COM1; QEMU default serial accepts this without setup. */
static void serial_init(void)
{
    outb(COM1_PORT + 1, 0x00);   /* disable interrupts */
    outb(COM1_PORT + 3, 0x80);   /* DLAB */
    outb(COM1_PORT, 0x0C);       /* divisor low: 115200 (115200/115200) */
    outb(COM1_PORT + 1, 0x00);   /* divisor high */
    outb(COM1_PORT + 3, 0x03);   /* 8N1, DLAB off */
    outb(COM1_PORT + 2, 0xC7);   /* FIFO enable */
    outb(COM1_PORT + 4, 0x0B);   /* DTR/RTS, OUT2 */
}

static void serial_putc(char c)
{
    while (!(inb(COM1_LSR) & 0x20))
        ;
    outb(COM1_PORT, (u8)c);
}

static void put_cell(int row, int col, char c, u8 color)
{
    VGA_BUFFER[row * VGA_COLS + col] = (u16)color << 8 | (u8)c;
}

static void clear_row(int row)
{
    for (int col = 0; col < VGA_COLS; col++)
        put_cell(row, col, ' ', cur_color);
}

void console_init(void)
{
    serial_init();
    cur_row = 0;
    cur_col = 0;
    for (int i = 0; i < VGA_CELLS; i++)
        VGA_BUFFER[i] = (u16)cur_color << 8 | (u8)' ';
}

static void scroll_up(void)
{
    for (int row = 1; row < VGA_ROWS; row++) {
        for (int col = 0; col < VGA_COLS; col++)
            VGA_BUFFER[(row - 1) * VGA_COLS + col] = VGA_BUFFER[row * VGA_COLS + col];
    }
    clear_row(VGA_ROWS - 1);
    cur_row = VGA_ROWS - 1;
}

void console_putc(char c)
{
    serial_putc(c);
    if (c == '\n') {
        cur_col = 0;
        cur_row++;
    } else if (c == '\b') {
        if (cur_col > 0) {
            cur_col--;
            put_cell(cur_row, cur_col, ' ', cur_color);
        }
    } else if (c >= ' ' && c <= '~') {
        put_cell(cur_row, cur_col, c, cur_color);
        cur_col++;
        if (cur_col >= VGA_COLS) {
            cur_col = 0;
            cur_row++;
        }
    }

    if (cur_row >= VGA_ROWS)
        scroll_up();
}

void console_puts(const char *s)
{
    while (*s)
        console_putc(*s++);
}

u64 console_write(const char *s, u64 len)
{
    if (!s || len == 0)
        return 0;

    for (u64 i = 0; i < len; i++)
        console_putc(s[i]);
    return len;
}
