/* ============================================================
 * MiniOS v0.8 — ATA PIO 读写（主通道）
 * 老式并口硬盘协议：选扇区 → 发读/写命令 → 等 DRQ → 搬数据。
 * QEMU 的 -drive 就是接在这上面的虚拟硬盘。
 * ============================================================ */
#include "kernel.h"

#define ATA_DATA    0x1F0
#define ATA_SECCNT  0x1F2
#define ATA_LBA_LO  0x1F3
#define ATA_LBA_MID 0x1F4
#define ATA_LBA_HI  0x1F5
#define ATA_DRIVE   0x1F6
#define ATA_STATUS  0x1F7
#define ATA_CMD     0x1F7

static void io_delay(void) { outb(0x80, 0); }   /* 往诊断口写一下当小停顿 */

/* v1.1：选主盘(0)或从盘(1)。两块盘接同一根线，靠 0x1F6 的
   drive 位区分——0xE0 是主盘，0xF0 是从盘（LBA 模式） */
static void ata_select(u32 lba, int slave) {
    outb(ATA_DRIVE, (slave ? 0xF0 : 0xE0) | ((lba >> 24) & 0x0F));
    io_delay();
}

static int ata_wait_drq(void) {
    for (int i = 0; i < 1000000; i++) {
        u8 st = inb(ATA_STATUS);
        if (st & 0x01) return -1;        /* ERR */
        if (st & 0x08) return 0;         /* DRQ：数据就绪 */
        if (!(st & 0x80)) { /* BSY 清了但没 DRQ，再等等 */ }
    }
    return -1;
}

static int ata_read(u32 lba, u32 count, u8 *buf, int slave) {
    for (u32 s = 0; s < count; s++) {
        ata_select(lba, slave);
        outb(ATA_SECCNT, 1);
        outb(ATA_LBA_LO, lba & 0xFF);
        outb(ATA_LBA_MID, (lba >> 8) & 0xFF);
        outb(ATA_LBA_HI, (lba >> 16) & 0xFF);
        outb(ATA_CMD, 0x20);             /* READ SECTORS */
        if (ata_wait_drq()) return -1;
        for (int i = 0; i < 256; i++)
            ((u16 *)buf)[i] = inw(ATA_DATA);
        buf += 512;
        lba++;
    }
    return 0;
}

static int ata_write(u32 lba, u32 count, const u8 *buf, int slave) {
    for (u32 s = 0; s < count; s++) {
        ata_select(lba, slave);
        outb(ATA_SECCNT, 1);
        outb(ATA_LBA_LO, lba & 0xFF);
        outb(ATA_LBA_MID, (lba >> 8) & 0xFF);
        outb(ATA_LBA_HI, (lba >> 16) & 0xFF);
        outb(ATA_CMD, 0x30);             /* WRITE SECTORS */
        if (ata_wait_drq()) return -1;
        for (int i = 0; i < 256; i++)
            outw(ATA_DATA, ((const u16 *)buf)[i]);
        buf += 512;
        lba++;
        /* 等这扇区真正落盘（BSY 清零）再发下一扇区 */
        for (int i = 0; i < 1000000; i++) {
            if (!(inb(ATA_STATUS) & 0x80)) break;
        }
    }
    outb(ATA_CMD, 0xE7);                 /* CACHE FLUSH：让 QEMU 真写进镜像 */
    for (int i = 0; i < 1000000; i++) {
        u8 st = inb(ATA_STATUS);
        if (!(st & 0x80) && !(st & 0x08)) break;   /* 忙完且不要数据了 */
    }
    return 0;
}

int ata_read_sectors(u32 lba, u32 count, u8 *buf) {
    return ata_read(lba, count, buf, 0);
}

int ata_write_sectors(u32 lba, u32 count, const u8 *buf) {
    return ata_write(lba, count, buf, 0);
}

/* v1.1：第二块盘（主通道从盘） */
int ata2_read_sectors(u32 lba, u32 count, u8 *buf) {
    return ata_read(lba, count, buf, 1);
}

int ata2_write_sectors(u32 lba, u32 count, const u8 *buf) {
    return ata_write(lba, count, buf, 1);
}
