/* XHG Turbo X V1.5 — ATA PIO driver (LBA28, master drive).
 *
 * Polls BSY/DRQ; no DMA. Used by the disk-backed MFS (dmfs.c). The caller
 * picks the base port: 0x1F0 primary master, 0x170 secondary master.
 *
 * Register map (base):
 *   +0 data, +1 error/features, +2 sector count, +3 LBA low,
 *   +4 LBA mid, +5 LBA high, +6 drive/head, +7 status/command.
 */
#include "xhg.h"

static u16 ata_base;

static void outb(u16 port, u8 val) { asm volatile("outb %0, %1" :: "a"(val), "d"(port)); }
static u8  inb(u16 port) { u8 r; asm volatile("inb %1, %0" : "=a"(r) : "d"(port)); return r; }
static void outw(u16 port, u16 val) { asm volatile("outw %0, %1" :: "a"(val), "d"(port)); }
static u16 inw(u16 port) { u16 r; asm volatile("inw %1, %0" : "=a"(r) : "d"(port)); return r; }

/* Wait until BSY clears. Returns 0 on success, -1 on timeout. */
static int ata_wait_bsy(u16 base, u32 timeout)
{
    for (u32 i = 0; i < timeout; i++) {
        if (!(inb(base + 7) & 0x80))
            return 0;
        for (volatile int d = 0; d < 2000; d++) { }
    }
    return -1;
}

/* Wait until DRQ set (or ERR). Returns 0 on DRQ, -1 on error/timeout. */
static int ata_wait_drq(u16 base, u32 timeout)
{
    for (u32 i = 0; i < timeout; i++) {
        u8 s = inb(base + 7);
        if (s & 0x01) return -1;      /* ERR */
        if (s & 0x08) return 0;       /* DRQ */
        for (volatile int d = 0; d < 2000; d++) { }
    }
    return -1;
}

/* Probe a master drive on base via IDENTIFY DEVICE. Returns 1 if present. */
i32 ata_probe(u16 base)
{
    ata_base = base;
    outb(base + 6, 0xE0);             /* master, LBA */
    outb(base + 2, 0);
    outb(base + 3, 0);
    outb(base + 4, 0);
    outb(base + 5, 0);
    outb(base + 7, 0xEC);             /* IDENTIFY DEVICE */
    if (ata_wait_bsy(base, 200000) < 0)
        return 0;
    u8 s = inb(base + 7);
    if (!(s & 0x08))
        return 0;
    for (int i = 0; i < 256; i++)     /* drain 256 words */
        inw(base);
    return 1;
}

i32 ata_read_sectors(u32 lba, u32 count, void *buf)
{
    if (count == 0 || count > 256 || !buf)
        return XHG_EINVAL;
    if (ata_wait_bsy(ata_base, 200000) < 0)
        return XHG_EIO;
    outb(ata_base + 2, (u8)count);
    outb(ata_base + 3, (u8)(lba & 0xFF));
    outb(ata_base + 4, (u8)((lba >> 8) & 0xFF));
    outb(ata_base + 5, (u8)((lba >> 16) & 0xFF));
    outb(ata_base + 6, 0xE0 | (u8)((lba >> 24) & 0x0F));
    outb(ata_base + 7, 0x20);         /* READ SECTORS */
    u16 *p = (u16 *)buf;
    for (u32 s = 0; s < count; s++) {
        if (ata_wait_drq(ata_base, 200000) < 0)
            return XHG_EIO;
        for (int i = 0; i < 256; i++)
            p[s * 256 + i] = inw(ata_base);
    }
    return XHG_OK;
}

i32 ata_write_sectors(u32 lba, u32 count, const void *buf)
{
    if (count == 0 || count > 256 || !buf)
        return XHG_EINVAL;
    if (ata_wait_bsy(ata_base, 200000) < 0)
        return XHG_EIO;
    outb(ata_base + 2, (u8)count);
    outb(ata_base + 3, (u8)(lba & 0xFF));
    outb(ata_base + 4, (u8)((lba >> 8) & 0xFF));
    outb(ata_base + 5, (u8)((lba >> 16) & 0xFF));
    outb(ata_base + 6, 0xE0 | (u8)((lba >> 24) & 0x0F));
    outb(ata_base + 7, 0x30);         /* WRITE SECTORS */
    const u16 *p = (const u16 *)buf;
    for (u32 s = 0; s < count; s++) {
        if (ata_wait_drq(ata_base, 200000) < 0)
            return XHG_EIO;
        for (int i = 0; i < 256; i++)
            outw(ata_base, p[s * 256 + i]);
    }
    outb(ata_base + 7, 0xE7);         /* FLUSH CACHE */
    ata_wait_bsy(ata_base, 200000);
    return XHG_OK;
}
