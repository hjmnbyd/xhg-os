/* ============================================================
 * MiniOS v1.2 — PCI 扫描
 * 主板上每个设备都有一张「身份证」（厂商 ID + 设备 ID），
 * CPU 通过 0xCF8/0xCFC 这对端口按地址查表读出来。
 * 我们只找一样东西：8086:100E——QEMU 模拟的 Intel e1000 网卡。
 * 找到后读它的 BAR0（寄存器区的物理地址），交给 vm_map_device 修路。
 * ============================================================ */
#include "kernel.h"

#define PCI_ADDR  0xCF8
#define PCI_DATA  0xCFC

static u32 pci_read(u8 bus, u8 dev, u8 fun, u8 off) {
    u32 addr = ((u32)0x80000000 | (bus << 16) | (dev << 11) |
                (fun << 8) | (off & 0xFC));
    outl(PCI_ADDR, addr);
    return inl(PCI_DATA);
}

static void pci_write(u8 bus, u8 dev, u8 fun, u8 off, u32 val) {
    u32 addr = ((u32)0x80000000 | (bus << 16) | (dev << 11) |
                (fun << 8) | (off & 0xFC));
    outl(PCI_ADDR, addr);
    outl(PCI_DATA, val);
}

u32 net_mmio_base[2];        /* 网卡寄存器区物理地址（BAR0），最多两张 */
int  net_card_count = 0;
int  net_card_found = 0;

void pci_init(void) {
    for (u32 dev = 0; dev < 32 && net_card_count < 2; dev++) {
        u32 id = pci_read(0, dev, 0, 0x00);
        u16 vendor = id & 0xFFFF;
        u16 device = id >> 16;
        if (vendor == 0xFFFF) continue;          /* 空槽位 */
        if (vendor == 0x8086 && device == 0x100E) {
            u32 bar0 = pci_read(0, dev, 0, 0x10);
            net_mmio_base[net_card_count++] = bar0 & ~0xFUL;  /* 低 4 位是类型标志，地址要去掉 */
            /* 打开设备总开关：IO|MEM 让寄存器区可访问，MASTER 允许网卡
             * 自己搬数据（DMA）。没有 MASTER 位，QEMU 会把所有 DMA 读写
             * 静默拦掉——描述符读回全零，包永远发不出去。 */
            pci_write(0, dev, 0, 0x04, 0x07);
        }
    }
    net_card_found = net_card_count > 0;
}
