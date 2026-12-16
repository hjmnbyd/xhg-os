/* XHG Turbo X V1.5 — disk-backed MFS.
 *
 * Layout on the ATA disk (512-byte sectors):
 *   sector 0      : superblock (magic "XHGMFS1", version, file_count,
 *                   next_free data sector, data_start)
 *   sectors 1..2  : directory, 16 entries x 64 bytes
 *   sector 3..    : file data, allocated contiguously from next_free
 *
 * The directory and superblock are cached in RAM and flushed on every change;
 * data is read/written straight to disk. Mount formats the disk if the magic
 * is absent, so a blank disk is ready on first boot.
 */
#include "xhg.h"

#define DMFS_MAGIC      "XHGMFS1"
#define DMFS_VERSION    1
#define DMFS_MAX_FILES  16
#define DMFS_DIR_SECTORS 2
#define DMFS_DATA_START 3
#define DMFS_ENTRY_SIZE 64

struct dmfs_sb {
    char magic[8];
    u32  version;
    u32  file_count;
    u32  next_free;
    u32  data_start;
    u32  total_sectors;
    u32  pad[119];
};

struct dmfs_entry {
    char name[32];
    u32  start;
    u32  size;
    u32  used;
    u32  pad[5];
};

static struct dmfs_entry dir[DMFS_MAX_FILES];
static u32 dmfs_next_free;
static int dmfs_mounted;
static u8 sector_buf[512] __attribute__((aligned(4)));

static void dmfs_flush_dir(void)
{
    /* Directory occupies sectors 1..2; write the 16 entries as two sectors. */
    for (u32 s = 0; s < DMFS_DIR_SECTORS; s++) {
        xhg_memcpy(sector_buf, &dir[s * 8], 512);
        ata_write_sectors(1 + s, 1, sector_buf);
    }
}

static void dmfs_flush_sb(void)
{
    struct dmfs_sb *sb = (struct dmfs_sb *)sector_buf;
    xhg_memcpy(sb->magic, DMFS_MAGIC, 8);
    sb->version = DMFS_VERSION;
    sb->file_count = 0;
    for (u32 i = 0; i < DMFS_MAX_FILES; i++)
        if (dir[i].used) sb->file_count++;
    sb->next_free = dmfs_next_free;
    sb->data_start = DMFS_DATA_START;
    sb->total_sectors = 0;
    ata_write_sectors(0, 1, sector_buf);
}

i32 dmfs_format(void)
{
    for (u32 i = 0; i < DMFS_MAX_FILES; i++) {
        dir[i].used = 0;
        dir[i].start = 0;
        dir[i].size = 0;
        dir[i].name[0] = '\0';
    }
    dmfs_next_free = DMFS_DATA_START;
    dmfs_flush_dir();
    dmfs_flush_sb();
    dmfs_mounted = 1;
    return XHG_OK;
}

i32 dmfs_mount(void)
{
    if (ata_read_sectors(0, 1, sector_buf) != XHG_OK)
        return XHG_EIO;
    struct dmfs_sb *sb = (struct dmfs_sb *)sector_buf;
    if (xhg_strcmp(sb->magic, DMFS_MAGIC) != 0)
        return dmfs_format();

    /* Load directory sectors 1..2 into RAM. */
    for (u32 s = 0; s < DMFS_DIR_SECTORS; s++) {
        if (ata_read_sectors(1 + s, 1, sector_buf) != XHG_OK)
            return XHG_EIO;
        xhg_memcpy(&dir[s * 8], sector_buf, 512);
    }
    dmfs_next_free = sb->next_free;
    dmfs_mounted = 1;
    return XHG_OK;
}

i32 dmfs_lookup(const char *name)
{
    if (!name)
        return -1;
    for (u32 i = 0; i < DMFS_MAX_FILES; i++) {
        if (dir[i].used && xhg_strcmp(dir[i].name, name) == 0)
            return (i32)i;
    }
    return -1;
}

i32 dmfs_create(const char *name)
{
    if (!name || xhg_strlen(name) == 0)
        return XHG_EINVAL;
    i32 idx = dmfs_lookup(name);
    if (idx >= 0)
        return idx;
    for (u32 i = 0; i < DMFS_MAX_FILES; i++) {
        if (!dir[i].used) {
            xhg_strncpy(dir[i].name, name, sizeof(dir[i].name));
            dir[i].start = 0;
            dir[i].size = 0;
            dir[i].used = 1;
            dmfs_flush_dir();
            dmfs_flush_sb();
            return (i32)i;
        }
    }
    return XHG_ERANGE;
}

i32 dmfs_write(i32 idx, const void *buf, u64 len)
{
    if (idx < 0 || idx >= DMFS_MAX_FILES || !dir[idx].used || !buf)
        return XHG_EINVAL;
    if (len > 4096)
        return XHG_ERANGE;

    if (dir[idx].start == 0) {
        u32 sectors = (u32)((len + 511) / 512);
        if (sectors == 0) sectors = 1;
        dir[idx].start = dmfs_next_free;
        dmfs_next_free += sectors;
    }

    /* Write data in 512-byte chunks; zero-fill the last sector. */
    u64 off = 0;
    while (off < len) {
        u64 chunk = len - off;
        if (chunk > 512) chunk = 512;
        xhg_memcpy(sector_buf, (const u8 *)buf + off, chunk);
        if (chunk < 512)
            for (u64 k = chunk; k < 512; k++) sector_buf[k] = 0;
        if (ata_write_sectors(dir[idx].start + (u32)(off / 512), 1, sector_buf) != XHG_OK)
            return XHG_EIO;
        off += chunk;
    }
    dir[idx].size = (u32)len;
    dmfs_flush_dir();
    dmfs_flush_sb();
    return (i32)len;
}

i32 dmfs_read(i32 idx, void *buf, u64 len)
{
    if (idx < 0 || idx >= DMFS_MAX_FILES || !dir[idx].used || !buf)
        return XHG_EINVAL;
    if (dir[idx].start == 0)
        return 0;
    if (len > dir[idx].size)
        len = dir[idx].size;

    u64 off = 0;
    while (off < len) {
        u64 chunk = len - off;
        if (chunk > 512) chunk = 512;
        if (ata_read_sectors(dir[idx].start + (u32)(off / 512), 1, sector_buf) != XHG_OK)
            return XHG_EIO;
        xhg_memcpy((u8 *)buf + off, sector_buf, chunk);
        off += chunk;
    }
    return (i32)len;
}

void dmfs_list(void)
{
    for (u32 i = 0; i < DMFS_MAX_FILES; i++) {
        if (dir[i].used) {
            console_puts("  ");
            console_puts(dir[i].name);
            console_puts("\n");
        }
    }
}
