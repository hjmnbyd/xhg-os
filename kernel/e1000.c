/* ============================================================
 * MiniOS v1.5 — e1000 网卡驱动（双卡版）
 * QEMU 模拟的 Intel 82540EM。收发都走「描述符环」：内核准备
 * 一圈缓冲区，把地址登记给网卡，网卡往里塞包/从里取包，
 * 我们轮询状态位看哪一圈转到了。不用中断，简单直接。
 * 寄存器全在 BAR0 的 MMIO 区（vm_map_device 修好路后直接读写）。
 * v1.5：状态收进「每张卡一份」的结构体，最多插两块卡——
 * 卡 1 接外网（slirp NAT），卡 2 接内网交换机，MiniOS 当路由器。
 * ============================================================ */
#include "kernel.h"

/* ---- 寄存器偏移（相对 BAR0） ---- */
#define REG_CTRL    0x0000
#define REG_EEPROM  0x0014
#define REG_RCTL    0x0100
#define REG_TCTL    0x0400
#define REG_RDBAL   0x2800   /* 收包环地址低 32 位 */
#define REG_RDBAH   0x2804
#define REG_RDLEN   0x2808
#define REG_RDH     0x2810
#define REG_RDT     0x2818
#define REG_TDBAL   0x3800   /* 发包环地址低 32 位 */
#define REG_TDBAH   0x3804
#define REG_TDLEN   0x3808
#define REG_TDH     0x3810
#define REG_TDT     0x3818

#define RING_LEN    8         /* 收发环各 8 个描述符 */
#define BUF_SIZE    2048      /* 每个缓冲区 2048 字节（以太网帧够用） */

/* ---- 描述符（网卡和内核的「交接单」） ---- */
struct tx_desc {
    u64 addr; u16 length; u8 cso; u8 cmd; u8 status; u8 css; u16 special;
};
struct rx_desc {
    u64 addr; u16 length; u16 csum; u8 status; u8 errors; u16 special;
};

/* 每张卡一整套家当：寄存器基址、收发环、缓冲区、MAC */
struct e1000_card {
    volatile struct tx_desc tx_ring[RING_LEN];
    volatile struct rx_desc rx_ring[RING_LEN];
    u8 tx_bufs[RING_LEN][BUF_SIZE];
    u64 rx_guard_lo;                       /* v1.89.65 金丝雀：DMA 越界写现行抓捕 */
    u8 rx_bufs[RING_LEN][BUF_SIZE];
    u64 rx_guard_hi;
    u32 mmio;
    u32 tx_tail, rx_cur;
    u8 mac[6];
} __attribute__((aligned(128)));
/* 环基址必须 128 字节对齐（QEMU 会砍掉 RDBA 低 4 位，真硬件要求更高）。
   不对齐的话 cards[1] 的环落在 8 的倍数上，QEMU 整体错位 8 字节，
   描述符回写会砸进隔壁字段——v1.5 卡 1 收不到包就是这个坑。 */

static struct e1000_card cards[2];
static int ncards = 0;

/* ---- v1.68：虚→实（KASLR 的账）----
 * v1.61 起 KASLR 把内核装到跟链接地址不一样的物理位置，虚拟≠物理。
 * 网卡 DMA 只认物理地址——以前拿虚拟地址当 DMA 地址，QEMU 从物理
 * 那头读到全零：帧发不出去、DD 不写回、DHCP 永远领不到 IP
 * （v1.40 之后网络没回归过，虫一直潜伏到 v1.68 才被抓）。
 * v1.89.65 错侧封堵：显式走内核 CR3（kpti_kcr3），不再读当前 CR3——
 * KPTI 双表下影子 CR3 上下文调用会把内核 VMA 换算成垃圾 DMA 地址
 * （RX DMA 坐实案头号嫌疑）。kpti_kcr3 未启用时（早启）回退当前 CR3。 */
u64 e1000_v2p(u64 va) {
    u64 cr3 = kpti_kcr3;
    if (!cr3) asm volatile("mov %%cr3, %0" : "=r"(cr3));
    u64 *pml4 = (u64 *)(cr3 & ~0xFFFULL);
    u64 e = pml4[(va >> 39) & 0x1FF];
    if (!(e & 1)) return 0;
    u64 *pdpt = (u64 *)(e & ~0xFFFULL);
    e = pdpt[(va >> 30) & 0x1FF];
    if (!(e & 1)) return 0;
    u64 *pd = (u64 *)(e & ~0xFFFULL);
    e = pd[(va >> 21) & 0x1FF];
    if (!(e & 1)) return 0;
    if ((e >> 7) & 1)                       /* 2MB 大页 */
        return (e & 0xFFC00000UL) | (va & 0x1FFFFF);
    u64 *pt = (u64 *)(e & ~0xFFFULL);
    e = pt[(va >> 12) & 0x1FF];
    if (!(e & 1)) return 0;
    return (e & 0xFFFFFFFFF000UL) | (va & 0xFFF);
}

static inline u32 er32(struct e1000_card *c, u32 off) {
    return *(volatile u32 *)(u64)(c->mmio + off);
}
static inline void ew32(struct e1000_card *c, u32 off, u32 v) {
    *(volatile u32 *)(u64)(c->mmio + off) = v;
}

/* MAC 存在网卡的小存储器（EEPROM）里，按字读三下拼出 6 字节 */
static u16 eeprom_read(struct e1000_card *c, u8 addr) {
    ew32(c, REG_EEPROM, ((u32)addr << 8) | 1);        /* 发起读 */
    while (!((er32(c, REG_EEPROM) >> 4) & 1))         /* 等完成位 */
        ;
    return (u16)(er32(c, REG_EEPROM) >> 16);          /* 数据在高 16 位 */
}

u8 my_mac[6];              /* 卡 1 的 MAC（旧代码的默认外网卡地址） */

/* v1.89.65 决定性实验：收包不上武装（RX DISARM）。
 * rnonic 对照坐实冻结与网卡在场强相关；本实验保留网卡但：
 * ①RDT 恒 0（收包环不交给网卡，无可 DMA 落点）；
 * ②RCTL 不写 EN（接收引擎不开）；
 * ③e1000_recv 的 RDT 回写守卫（环未武装永不回写）。
 * 判据：冻结消失=RX DMA 通道坐实（包到即 DMA 进紧邻 HEAP_BASE 的
 * rx_bufs，错侧/越界踩堆底首块）；冻结依旧=RX DMA 洗白，回查 IRQ/
 * MMIO/发包路径。实验结论落地后本开关回 0，由真修法接替。 */
#define E1000_RX_DISARM 0
#define E1000_RX_DISCARD 0   /* v1.89.67：实验收官，恢复交付，验证 TX 锁修复 */

/* ---- v1.89.65 金丝雀与 DMA 审计 ---- */
#define RXG_MAGIC 0x52473138393635ULL   /* "RG18965" */
static volatile int rxg_barked;         /* 只叫一次，防风暴 */
static void rxg_paint(struct e1000_card *c) {
    c->rx_guard_lo = RXG_MAGIC;
    c->rx_guard_hi = RXG_MAGIC;
}
static void rxg_audit(struct e1000_card *c, int card) {
    if (rxg_barked) return;
    if (c->rx_guard_lo != RXG_MAGIC || c->rx_guard_hi != RXG_MAGIC) {
        serial_puts("[rxg] card=");
        serial_putint(card);
        serial_puts(" lo=");
        serial_puthex64(c->rx_guard_lo);
        serial_puts(" hi=");
        serial_puthex64(c->rx_guard_hi);
        serial_puts("\n");
        rxg_barked = 1;
    }
}

static void e1000_init(struct e1000_card *c, u32 bar) {
    c->mmio = bar;

    /* 读 MAC */
    u16 w0 = eeprom_read(c, 0), w1 = eeprom_read(c, 1), w2 = eeprom_read(c, 2);
    c->mac[0] = w0 & 0xFF;  c->mac[1] = w0 >> 8;
    c->mac[2] = w1 & 0xFF;  c->mac[3] = w1 >> 8;
    c->mac[4] = w2 & 0xFF;  c->mac[5] = w2 >> 8;

    /* v1.89.65：先换算后武装——任何落点换算为 0（未映射）即拒绝武装 */
    rxg_paint(c);
    {
        u64 rxb = e1000_v2p((u64)c->rx_ring);
        u64 b0 = e1000_v2p((u64)c->rx_bufs[0]);
        u64 txb = e1000_v2p((u64)c->tx_ring);
        serial_puts("[dma] rxring=");
        serial_puthex64(rxb);
        serial_puts(" rxbuf0=");
        serial_puthex64(b0);
        serial_puts(" txring=");
        serial_puthex64(txb);
        serial_puts("\n");
        if (!rxb || !b0 || !txb) {
            serial_puts("[dma] V2P-FAIL rx engine stays disarmed\n");
            return;
        }
    }
    /* 收包环：一圈缓冲区登记给网卡，RDT=len-1 表示全部交出去了 */
    for (int i = 0; i < RING_LEN; i++) {
        c->rx_ring[i].addr = e1000_v2p((u64)c->rx_bufs[i]);
        c->rx_ring[i].status = 0;
    }
    {
        u64 rxb = e1000_v2p((u64)c->rx_ring);
        ew32(c, REG_RDBAL, (u32)rxb);
        ew32(c, REG_RDBAH, (u32)(rxb >> 32));
    }
    ew32(c, REG_RDLEN, RING_LEN * 16);
    ew32(c, REG_RDH, 0);
#if !E1000_RX_DISARM
    ew32(c, REG_RDT, RING_LEN - 1);      /* 实验版：环不交给网卡，RDT 恒 0 */
#endif

    /* 发包环：status=1 表示「这单已签收」，槽位全空可发 */
    for (int i = 0; i < RING_LEN; i++) c->tx_ring[i].status = 1;
    {
        u64 txb = e1000_v2p((u64)c->tx_ring);
        ew32(c, REG_TDBAL, (u32)txb);
        ew32(c, REG_TDBAH, (u32)(txb >> 32));
    }
    ew32(c, REG_TDLEN, RING_LEN * 16);
    ew32(c, REG_TDH, 0);
    ew32(c, REG_TDT, 0);

    /* 起链路：SLU 让网卡把网线「插上」 */
    ew32(c, REG_CTRL, er32(c, REG_CTRL) | (1 << 6));
    /* 收包开关：收广播/多播，缓冲 2048 */
#if E1000_RX_DISARM
    ew32(c, REG_RCTL, 0x001A);              /* 实验版：UPE|MPE|BAM，摘掉 EN，收包引擎不上电 */
#else
    ew32(c, REG_RCTL, 0x801A);              /* EN|UPE|MPE|BAM */
#endif
    /* 发包开关：PSP 让包凑不满也照发（别攒着） */
    ew32(c, REG_TCTL, 0x0A);                /* EN|PSP */
}

int e1000_card_count(void) { return ncards; }
u8 *e1000_mac(int card) { return cards[card].mac; }

void e1000_init_all(const u32 *bars, int n) {
    if (n > 2) n = 2;
    for (int i = 0; i < n; i++) e1000_init(&cards[i], bars[i]);
    ncards = n;
    for (int i = 0; i < 6; i++) my_mac[i] = cards[0].mac[i];
}

/* 发一帧。等上一单签收完才发下一单（环够转就行）
   v1.89.67：签收等待加超时兜底——TDH 卡死/描述符被竞态写坏时
   不再永久自旋吊死调用核（冻结案 task_heartbeat+0x9c 签名根源之一） */
int e1000_send(int card, const void *data, u32 len) {
    struct e1000_card *c = &cards[card];
    if (len > BUF_SIZE) return -1;
    u64 spin = 0;
    while (!(c->tx_ring[c->tx_tail].status & 1)) {   /* 等这个槽位空出来 */
        if (++spin > 50000000ULL) return -1;         /* ~数秒仍无签收：放弃这单 */
        asm volatile("pause");
    }
    for (u32 i = 0; i < len; i++) c->tx_bufs[c->tx_tail][i] = ((const u8 *)data)[i];
    c->tx_ring[c->tx_tail].addr = e1000_v2p((u64)c->tx_bufs[c->tx_tail]);
    c->tx_ring[c->tx_tail].length = (u16)len;
    c->tx_ring[c->tx_tail].cmd = 0x0B;   /* EOP|IFCS|RS：整包+校验+要回执 */
    c->tx_ring[c->tx_tail].status = 0;
    ew32(c, REG_TDT, (c->tx_tail + 1) % RING_LEN);   /* 通知网卡：该你了 */
    c->tx_tail = (c->tx_tail + 1) % RING_LEN;
    return 0;
}

/* 收一帧。没包返回 0，有包返回长度并拷进 out */
u32 e1000_recv(int card, void *out) {
    struct e1000_card *c = &cards[card];
    rxg_audit(c, card);   /* v1.89.65：DMA 越界写现行抓捕 */
    if (!(c->rx_ring[c->rx_cur].status & 1)) return 0;  /* 这单还没送到 */
#if E1000_RX_DISCARD
    /* 实验版 v1.89.66：包到即弃——DMA 照走、环照转，但不清点不交付。
       判据：冻结仍在=案在 DMA/环层；冻结消失=案在收包交付后的网络栈处理。 */
    c->rx_ring[c->rx_cur].status = 0;
    ew32(c, REG_RDT, c->rx_cur);
    c->rx_cur = (c->rx_cur + 1) % RING_LEN;
    return 0;
#endif
    u32 len = c->rx_ring[c->rx_cur].length;
    if (len > BUF_SIZE) len = BUF_SIZE;
    for (u32 i = 0; i < len; i++) ((u8 *)out)[i] = c->rx_bufs[c->rx_cur][i];
    c->rx_ring[c->rx_cur].status = 0;                /* 缓冲区还给网卡 */
#if !E1000_RX_DISARM
    ew32(c, REG_RDT, c->rx_cur);                     /* 实验版：不回写 RDT，环保持不上武装 */
#endif
    c->rx_cur = (c->rx_cur + 1) % RING_LEN;
    return len;
}

/* 调试探针：把卡 1 收发环和硬件指针的现场打出来 */
void e1000_debug(void) {
    for (int card = 0; card < ncards; card++) {
    struct e1000_card *c = &cards[card];
    printf("[dbg%d] TDH=%x TDT=%x RDH=%x RDT=%x\n", card,
           er32(c, REG_TDH), er32(c, REG_TDT), er32(c, REG_RDH), er32(c, REG_RDT));
    printf("[dbg%d] CTRL=%x STATUS=%x RCTL=%x TCTL=%x\n", card,
           er32(c, REG_CTRL), er32(c, 0x0008), er32(c, REG_RCTL), er32(c, REG_TCTL));
    printf("[dbg%d] RDBA=%x%08x TDBA=%x%08x RDLEN=%x TDLEN=%x\n", card,
           er32(c, REG_RDBAH), er32(c, REG_RDBAL), er32(c, REG_TDBAH), er32(c, REG_TDBAL),
           er32(c, REG_RDLEN), er32(c, REG_TDLEN));
    printf("[dbg%d] ring: rx=%x tx=%x rxb=%x txb=%x\n", card,
           (u32)(u64)c->rx_ring, (u32)(u64)c->tx_ring,
           (u32)(u64)c->rx_bufs, (u32)(u64)c->tx_bufs);
    printf("[dbg%d] scan rx regs:\n", card);
    for (u32 o = 0x2800; o <= 0x2818; o += 4) printf(" %x=%x", o, er32(c, o));
    printf("\n[dbg%d] scan tx regs:\n", card);
    for (u32 o = 0x3800; o <= 0x3818; o += 4) printf(" %x=%x", o, er32(c, o));
    printf("\n");
    printf("[dbg%d] tx st:", card);
    for (int i = 0; i < RING_LEN; i++) printf(" %x", c->tx_ring[i].status);
    printf("\n[dbg%d] rx st:", card);
    for (int i = 0; i < RING_LEN; i++) printf(" %x", c->rx_ring[i].status);
    printf("\n[dbg%d] rx len:", card);
    for (int i = 0; i < RING_LEN; i++) printf(" %x", c->rx_ring[i].length);
    printf("\n[dbg%d] rx_cur=%x rxdesc0:", card, c->rx_cur);
    {
        const volatile u8 *d = (const volatile u8 *)&c->rx_ring[0];
        for (int i = 0; i < 16; i++) printf(" %x", d[i]);
    }
    printf("\n");
    }
}
