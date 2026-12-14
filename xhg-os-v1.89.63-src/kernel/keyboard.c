/* ============================================================
 * MiniOS v0.9 — 键盘驱动（IRQ1，端口 0x60）
 * Shift 修饰键、按键环形队列、0xE0 扩展键（方向键）。
 * v0.9：Caps Lock 大小写锁定 + 键盘灯（0xED 命令，先等 ACK）。
 * 中断只管收集进队列，shell 来取。
 * ============================================================ */
#include "kernel.h"

#define QSIZE 128
static char keyq[QSIZE];
static volatile int q_head = 0, q_tail = 0;
static int shift = 0;
static int ctrl = 0;                 /* v1.31：Ctrl 修饰键（ISIG 的 Ctrl+C 靠它） */
static int ext = 0;                  /* 收到 0xE0 前缀，下一码是扩展键 */
static int caps = 0;                 /* Caps Lock 状态 */
static int caps_down = 0;            /* 防连击：按住不放只切一次 */
static int await_ack = 0;            /* 发了 0xED，等键盘回 ACK */
static u8 led_pending = 0;           /* ACK 之后要补写的灯位 */

static const char kbd_map[128] = {
    0, 27,  '1','2','3','4','5','6','7','8','9','0','-','=',
    '\b','\t','q','w','e','r','t','y','u','i','o','p','[',']',
    '\n', 0,
    'a','s','d','f','g','h','j','k','l',';','\'','`',
    0,  '\\','z','x','c','v','b','n','m',',','.','/',
    0,  '*', 0,  ' '
};

static const char kbd_map_shift[128] = {
    0, 27,  '!','@','#','$','%','^','&','*','(',')','_','+',
    '\b','\t','Q','W','E','R','T','Y','U','I','O','P','{','}',
    '\n', 0,
    'A','S','D','F','G','H','J','K','L',':','"','~',
    0,  '|','Z','X','C','V','B','N','M','<','>','?',
    0,  '*', 0,  ' '
};

static void kbd_enqueue(char c) {
    int next = (q_head + 1) % QSIZE;
    if (next == q_tail) return;          /* 队列满，丢键 */
    keyq[q_head] = c;
    q_head = next;
}

int kbd_getchar(void) {
    if (q_tail == q_head) return -1;
    char c = keyq[q_tail];
    q_tail = (q_tail + 1) % QSIZE;
    return c;
}

/* v1.76：非消耗查询——队列里有没有键。poll/select 的控制台
 * 就绪判定用它（以前控制台恒「就绪」，select 空转；现在有键
 * 才醒，没键真睡）。 */
int kbd_avail(void) {
    return q_tail != q_head;
}

/* 点灯：先发 0xED 命令，键盘会回 0xFA ACK，ACK 到了再补灯位字节 */
static void update_led(void) {
    outb(0x60, 0xED);
    await_ack = 1;
    led_pending = caps ? 4 : 0;      /* bit2 = Caps Lock 灯 */
}

void kb_handler(void) {
    u8 sc = inb(0x60);
    if (await_ack) {                     /* 灯命令的两步协议：第二步 */
        if (sc == 0xFA) {                /* ACK 到了，补写灯位 */
            outb(0x60, led_pending);
            await_ack = 0;
        }
        irq_eoi();                       /* v1.63：EOI 统一走 LAPIC/IOAPIC */
        return;
    }
    if (ext) {                           /* 上一码是 0xE0：方向键等扩展键 */
        ext = 0;
        if (sc < 0x80) {
            if (sc == 0x48) kbd_enqueue(1);      /* ↑ */
            else if (sc == 0x50) kbd_enqueue(2); /* ↓ */
            else if (sc == 0x1D) ctrl = 1;       /* 右 Ctrl 按下 */
        } else {
            sc &= 0x7F;
            if (sc == 0x1D) ctrl = 0;            /* 右 Ctrl 松开 */
        }
    } else if (sc == 0xE0) {
        ext = 1;                         /* 前缀码，等下一码 */
    } else if (sc < 0x80) {              /* 按下 */
        if (sc == 0x2A || sc == 0x36) {
            shift = 1;
        } else if (sc == 0x1D) {
            ctrl = 1;                    /* 左 Ctrl 按下 */
        } else if (sc == 0x3A) {         /* Caps Lock：只在按下沿切换 */
            if (!caps_down) { caps = !caps; update_led(); }
            caps_down = 1;
        } else {
            char c = shift ? kbd_map_shift[sc] : kbd_map[sc];
            /* 字母跟 Caps Lock 联动：与 Shift 是异或效果 */
            if (c >= 'a' && c <= 'z') {
                if (caps) c -= 32;
            } else if (c >= 'A' && c <= 'Z') {
                if (caps) c += 32;       /* Shift+Caps 一起按 = 小写 */
            }
            /* v1.31：Ctrl+字母 → 控制字符（c=3 就是 Ctrl+C，ISIG 用） */
            if (ctrl && c >= 'a' && c <= 'z') c -= 96;
            else if (ctrl && c >= 'A' && c <= 'Z') c -= 64;
            if (c) kbd_enqueue(c);
        }
    } else {                             /* 松开 */
        sc &= 0x7F;
        if (sc == 0x2A || sc == 0x36) shift = 0;
        else if (sc == 0x1D) ctrl = 0;
        else if (sc == 0x3A) caps_down = 0;
    }
    irq_eoi();                           /* v1.63：EOI 统一走 LAPIC/IOAPIC */
}
