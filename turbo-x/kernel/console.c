/* XHG Turbo X — early VGA text console.
 * The bootloader/long-mode environment maps the standard VGA text buffer at
 * 0xB8000. This module only owns kernel-side text output for the early skeleton.
 */
#include "xhg.h"

#define VGA_BUFFER ((volatile u16 *)0xB8000)
#define VGA_COLS   80
#define VGA_ROWS   25
#define VGA_CELLS  (VGA_COLS * VGA_ROWS)

static int  cur_row;
static int  cur_col;
static u8   cur_color = 0x0F; /* light gray on black */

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
