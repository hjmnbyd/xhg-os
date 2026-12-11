/* ============================================================
 * MiniOS v1.7 — PS/2 鼠标驱动（IRQ12）
 * 跟键盘一个思路：中断只收字节进三字节包，桌面来取。
 * 初始化四步：开辅助设备 → 读改写控制器命令字节（放行 IRQ12）
 *   → 0xF6 设默认参数 → 0xF4 允许上报。
 * 包格式：[0]=标志位（bit3 恒 1，bit4/5 X/Y 符号，bit6/7 溢出）
 *         [1]=X 位移，[2]=Y 位移（屏幕坐标 Y 反着来）。
 * ============================================================ */
#include "kernel.h"

static volatile int  m_state = 0;      /* 收包状态机：0 等首字节 */
static volatile int  m_dx = 0, m_dy = 0;   /* 累计位移，桌面取走后清零 */
static volatile int  m_btn = 0;        /* bit0=左键 bit1=右键 */
static volatile int  m_on = 0;         /* 初始化成功才有数据 */

/* 等控制器输入缓冲空（能写命令） */
static void wait_write(void) {
    for (int i = 0; i < 100000; i++)
        if ((inb(0x64) & 2) == 0) return;
}
/* 等控制器输出缓冲有数据（能读） */
static void wait_read(void) {
    for (int i = 0; i < 100000; i++)
        if (inb(0x64) & 1) return;
}
static void cmd2mouse(u8 b) {           /* 发给鼠标（不是键盘） */
    wait_write(); outb(0x64, 0xD4);
    wait_write(); outb(0x60, b);
}
static u8 mouse_ack(void) {
    wait_read();
    return inb(0x60);
}

/* 中断处理：收满三字节包，位移累计起来等桌面取 */
void mouse_irq(void) {
    u8 b = inb(0x60);
    irq_eoi();                             /* v1.63：EOI 统一走 LAPIC/IOAPIC */
    if (m_state == 0) {
        if (!(b & 0x08)) return;               /* 不同步的字节，丢 */
        m_btn = b & 7;
        m_state = 1;
    } else if (m_state == 1) {
        m_dx += (signed char)b;
        m_state = 2;
    } else {
        m_dy -= (signed char)b;                /* 屏幕 Y 向下，鼠标 Y 向上 */
        m_state = 0;
    }
}

int mouse_on(void) { return m_on; }
int mouse_btn(void) { return m_btn; }

/* 轮询喂包：桌面循环每圈调一次。只碰鼠标字节（AUX=1），
 * 键盘字节留给 IRQ1 的队列，两不打架。 */
void mouse_poll(void) {
    u8 st = inb(0x64);
    if (!(st & 1) || !(st & 0x20)) return;   /* 没数据或不是鼠标的 */
    u8 b = inb(0x60);
    if (m_state == 0) {
        if (!(b & 0x08)) return;             /* 不同步的字节，丢 */
        m_btn = b & 7;
        m_state = 1;
    } else if (m_state == 1) {
        m_dx += (signed char)b;
        m_state = 2;
    } else {
        m_dy -= (signed char)b;              /* 屏幕 Y 向下，鼠标 Y 向上 */
        m_state = 0;
    }
}

/* 取走累计位移（取完清零） */
void mouse_delta(int *dx, int *dy) {
    *dx = m_dx; *dy = m_dy;
    m_dx = 0; m_dy = 0;
}

void mouse_init(void) {
    /* 整个初始化关中断：命令字节和 ACK 都走 0x60 端口，
     * 键盘中断要是插进来把命令字节当扫描码读走，写回去的就是
     * 垃圾，IRQ12 永远放不开（实测踩过）。 */
    asm volatile("cli");
    /* 1. 开辅助设备（控制器命令 0xA8） */
    wait_write(); outb(0x64, 0xA8);
    /* 2. 读命令字节，放行 IRQ12（bit1=1）、不关鼠标时钟（bit5=0） */
    wait_write(); outb(0x64, 0x20);
    u8 c = mouse_ack();
    c = (c | 2) & ~0x20;
    wait_write(); outb(0x64, 0x60);
    wait_write(); outb(0x60, c);
    /* 3. 默认参数（1:1 缩放、每秒 100 次采样） */
    cmd2mouse(0xF6); mouse_ack();
    /* 4. 允许上报（开始发包） */
    cmd2mouse(0xF4); mouse_ack();
    /* 5. 排干输出缓冲里残留的字节（ACK 之类），别卡住中断线 */
    for (int i = 0; i < 8 && (inb(0x64) & 1); i++) inb(0x60);
    asm volatile("sti");
    m_on = 1;
}
