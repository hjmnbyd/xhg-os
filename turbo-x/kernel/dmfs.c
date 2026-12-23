/* XHG Turbo X V1.6 — disk-backed MFS.
 *
 * Layout on the ATA disk (512-byte sectors):
 *   sector 0      : superblock (magic "XHGMFS1", version, file_count,
 *                   next_free data sector, data_start)
 *   sectors 1..4  : directory, 32 entries x 64 bytes
 *   sectors 5..6  : free-sector bitmap (2 sectors = 8192 bits, one bit per
 *                   data sector starting at DMFS_DATA_START)
 *   sector 7..     : file data, allocated contiguously from the bitmap
 *
 * The directory, superblock and bitmap are cached in RAM and flushed on every
 * change; data is read/written straight to disk. Mount formats the disk if the
 * magic or version is absent, so a blank disk is ready on first boot.
 *
 * V1.6: unlink() clears the directory entry and frees its sectors back into
 * the bitmap; a later create/write reuses the freed run instead of appending.
 * V1.23: directory widened 16->32 entries (4 sectors) so the system-wide
 * fd budget test can hold 20 live fds backed by distinct files.
 */
#include "xhg.h"

#define DMFS_MAGIC      "XHGMFS1"
#define DMFS_VERSION    2
#define DMFS_MAX_FILES  32
#define DMFS_DIR_SECTORS 4
#define DMFS_BITMAP_SECTORS 2
#define DMFS_BITMAP_START (1 + DMFS_DIR_SECTORS)
#define DMFS_DATA_START   (DMFS_BITMAP_START + DMFS_BITMAP_SECTORS)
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
static u8 bitmap[DMFS_BITMAP_SECTORS * 512];
static u32 dmfs_next_free;
static int dmfs_mounted;
static u8 sector_buf[512] __attribute__((aligned(4)));

/* V1.18: MFS mutation lock. On single-CPU TCG the tick IRQ can preempt a
 * syscall mid-allocation; cli/sti makes the create/write/unlink/defrag
 * critical section atomic against preemption so two user processes cannot
 * interleave bitmap/directory updates. The lock is non-reentrant; internal
 * helpers (alloc_run/free_run) are called only from within a locked section. */
static volatile int dmfs_lock_held = 0;
static void dmfs_lock(void)
{
    asm volatile("cli");
    while (dmfs_lock_held) { }
    dmfs_lock_held = 1;
}
static void dmfs_unlock(void)
{
    dmfs_lock_held = 0;
    asm volatile("sti");
}

/* ---- free-sector bitmap ---- */

static u32 bm_max_bits(void)
{
    return (u32)DMFS_BITMAP_SECTORS * 512 * 8;
}

static void bm_set(u32 sector)
{
    u32 bit = sector - DMFS_DATA_START;
    if (bit >= bm_max_bits())
        return;
    bitmap[bit >> 3] |= (u8)(1u << (bit & 7));
}

static void bm_clear(u32 sector)
{
    u32 bit = sector - DMFS_DATA_START;
    if (bit >= bm_max_bits())
        return;
    bitmap[bit >> 3] &= (u8)~(1u << (bit & 7));
}

static int bm_test(u32 sector)
{
    u32 bit = sector - DMFS_DATA_START;
    if (bit >= bm_max_bits())
        return 0;
    return (bitmap[bit >> 3] >> (bit & 7)) & 1;
}

static void dmfs_flush_bitmap(void)
{
    for (u32 s = 0; s < DMFS_BITMAP_SECTORS; s++) {
        xhg_memcpy(sector_buf, &bitmap[s * 512], 512);
        ata_write_sectors(DMFS_BITMAP_START + s, 1, sector_buf);
    }
}

/* Allocate n consecutive free sectors; returns start sector or -1. */
static i32 dmfs_alloc_run(u32 n)
{
    if (n == 0)
        return -1;
    u32 maxbit = bm_max_bits();
    for (u32 s = DMFS_DATA_START; s < DMFS_DATA_START + maxbit; s++) {
        if (bm_test(s))
            continue;
        u32 run = 0;
        for (u32 k = 0; k < n; k++) {
            if (s + k >= DMFS_DATA_START + maxbit || bm_test(s + k))
                break;
            run++;
        }
        if (run == n) {
            for (u32 k = 0; k < n; k++)
                bm_set(s + k);
            if (s + n > dmfs_next_free)
                dmfs_next_free = s + n;
            return (i32)s;
        }
        s += run;
    }
    return -1;
}

static void dmfs_free_run(u32 start, u32 n)
{
    for (u32 k = 0; k < n; k++)
        bm_clear(start + k);
}

static void dmfs_flush_dir(void)
{
    /* Directory occupies sectors 1..DMFS_DIR_SECTORS; write entries sector by sector. */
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
    for (u32 i = 0; i < sizeof(bitmap); i++)
        bitmap[i] = 0;
    dmfs_next_free = DMFS_DATA_START;
    dmfs_flush_dir();
    dmfs_flush_bitmap();
    dmfs_flush_sb();
    dmfs_mounted = 1;
    return XHG_OK;
}

i32 dmfs_mount(void)
{
    if (ata_read_sectors(0, 1, sector_buf) != XHG_OK)
        return XHG_EIO;
    struct dmfs_sb *sb = (struct dmfs_sb *)sector_buf;
    if (xhg_strcmp(sb->magic, DMFS_MAGIC) != 0 || sb->version != DMFS_VERSION)
        return dmfs_format();

    /* Load directory sectors 1..DMFS_DIR_SECTORS into RAM. */
    for (u32 s = 0; s < DMFS_DIR_SECTORS; s++) {
        if (ata_read_sectors(1 + s, 1, sector_buf) != XHG_OK)
            return XHG_EIO;
        xhg_memcpy(&dir[s * 8], sector_buf, 512);
    }
    /* Load bitmap sectors DMFS_BITMAP_START.. into RAM. */
    for (u32 s = 0; s < DMFS_BITMAP_SECTORS; s++) {
        if (ata_read_sectors(DMFS_BITMAP_START + s, 1, sector_buf) != XHG_OK)
            return XHG_EIO;
        xhg_memcpy(&bitmap[s * 512], sector_buf, 512);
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
    dmfs_lock();
    i32 idx = dmfs_lookup(name);
    if (idx >= 0) {
        dmfs_unlock();
        return idx;
    }
    for (u32 i = 0; i < DMFS_MAX_FILES; i++) {
        if (!dir[i].used) {
            xhg_strncpy(dir[i].name, name, sizeof(dir[i].name));
            dir[i].start = 0;
            dir[i].size = 0;
            dir[i].used = 1;
            dmfs_flush_dir();
            dmfs_flush_sb();
            dmfs_unlock();
            return (i32)i;
        }
    }
    dmfs_unlock();
    return XHG_ERANGE;
}

/* Assumes dmfs_lock() is held. Rewrite the whole file from buf (len bytes):
 * allocate the new run first so a failed allocation keeps the old data intact,
 * only then free the old run. */
static i32 dmfs_rewrite_locked(i32 idx, const void *buf, u64 len)
{
    if (len > 4096)
        return XHG_ERANGE;
    u32 sectors = (u32)((len + 511) / 512);
    if (sectors == 0)
        sectors = 1;

    i32 new_start = dmfs_alloc_run(sectors);
    if (new_start < 0)
        return XHG_ENOMEM;
    if (dir[idx].start != 0) {
        u32 old_sectors = (dir[idx].size + 511) / 512;
        dmfs_free_run(dir[idx].start, old_sectors);
    }
    dir[idx].start = (u32)new_start;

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
    dmfs_flush_bitmap();
    dmfs_flush_sb();
    return (i32)len;
}

i32 dmfs_write(i32 idx, const void *buf, u64 len)
{
    if (idx < 0 || idx >= DMFS_MAX_FILES || !dir[idx].used || !buf)
        return XHG_EINVAL;
    if (len > 4096)
        return XHG_ERANGE;
    dmfs_lock();
    i32 r = dmfs_rewrite_locked(idx, buf, len);
    dmfs_unlock();
    return r;
}

i32 dmfs_read(i32 idx, void *buf, u64 len)
{
    return dmfs_read_at(idx, buf, len, 0);
}

/* V1.24: read len bytes starting at byte offset off, handling partial
 * first/last sectors. Returns bytes read (0 at EOF). */
i32 dmfs_read_at(i32 idx, void *buf, u64 len, u64 off)
{
    if (idx < 0 || idx >= DMFS_MAX_FILES || !dir[idx].used || !buf)
        return XHG_EINVAL;
    if (dir[idx].start == 0)
        return 0;
    if (off >= dir[idx].size)
        return 0;
    u64 avail = dir[idx].size - off;
    if (len > avail)
        len = avail;

    u64 done = 0;
    while (done < len) {
        u64 cur = off + done;
        u32 sec = dir[idx].start + (u32)(cur / 512);
        u32 in = (u32)(cur % 512);
        u64 chunk = len - done;
        if (chunk > 512 - in)
            chunk = 512 - in;
        if (ata_read_sectors(sec, 1, sector_buf) != XHG_OK)
            return XHG_EIO;
        xhg_memcpy((u8 *)buf + done, sector_buf + in, chunk);
        done += chunk;
    }
    return (i32)len;
}

/* V1.24: write len bytes at byte offset off. Read-modify-write: pull the
 * existing file into a RAM buffer, patch [off, off+len), then rewrite the
 * whole file so neighbors are preserved. */
i32 dmfs_write_at(i32 idx, const void *buf, u64 len, u64 off)
{
    if (idx < 0 || idx >= DMFS_MAX_FILES || !dir[idx].used || !buf)
        return XHG_EINVAL;
    if (len > 4096 || off > 4096 || off + len > 4096)
        return XHG_ERANGE;

    static u8 rw[4096];
    dmfs_lock();
    u32 old = dir[idx].size;
    if (old > 0) {
        i32 r = dmfs_read_at(idx, rw, old, 0);
        if (r < 0) {
            dmfs_unlock();
            return r;
        }
    }
    for (u64 k = 0; k < len; k++)
        rw[off + k] = ((const u8 *)buf)[k];
    u64 newsize = off + len;
    if (newsize < old)
        newsize = old;
    i32 r = dmfs_rewrite_locked(idx, rw, newsize);
    dmfs_unlock();
    if (r < 0)
        return r;
    /* Return the bytes written at this offset, not the whole rewritten size. */
    return (i32)len;
}

/* V1.6: delete a file, free its sectors back into the bitmap and clear the
 * directory entry. Returns XHG_ENOENT for a missing entry. */
i32 dmfs_unlink(i32 idx)
{
    if (idx < 0 || idx >= DMFS_MAX_FILES || !dir[idx].used)
        return XHG_ENOENT;
    dmfs_lock();
    if (dir[idx].start != 0) {
        u32 sectors = (dir[idx].size + 511) / 512;
        dmfs_free_run(dir[idx].start, sectors);
    }
    dir[idx].used = 0;
    dir[idx].start = 0;
    dir[idx].size = 0;
    dir[idx].name[0] = '\0';
    dmfs_flush_dir();
    dmfs_flush_bitmap();
    dmfs_flush_sb();
    dmfs_unlock();
    return XHG_OK;
}

i32 dmfs_is_mounted(void)
{
    return dmfs_mounted;
}

u32 dmfs_entry_start(i32 idx)
{
    if (idx < 0 || idx >= DMFS_MAX_FILES || !dir[idx].used)
        return 0;
    return dir[idx].start;
}

u32 dmfs_entry_size(i32 idx)
{
    if (idx < 0 || idx >= DMFS_MAX_FILES || !dir[idx].used)
        return 0;
    return dir[idx].size;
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

/* V1.15: count set bits in the free-sector bitmap. */
static u32 dmfs_bitmap_used(void)
{
    u32 n = 0;
    for (u32 i = 0; i < sizeof(bitmap); i++) {
        u8 b = bitmap[i];
        while (b) {
            n += (u32)(b & 1);
            b >>= 1;
        }
    }
    return n;
}

static void dmfs_print_u32(u32 v)
{
    char tmp[12];
    i32 n = 0;
    if (v == 0) {
        console_putc('0');
        return;
    }
    while (v) { tmp[n++] = (char)('0' + v % 10); v /= 10; }
    while (n > 0) console_putc(tmp[--n]);
}

/* V1.15: consistency check. Every used entry's sector run must be marked in
 * the bitmap; no two entries may overlap; the sum of allocated sectors must
 * equal the bitmap set-bit count. Returns XHG_OK or XHG_EIO with a report. */
i32 dmfs_verify(void)
{
    u32 allocated = 0;
    for (u32 i = 0; i < DMFS_MAX_FILES; i++) {
        if (!dir[i].used)
            continue;
        u32 sectors = (dir[i].size + 511) / 512;
        if (sectors == 0)
            sectors = 1;
        for (u32 k = 0; k < sectors; k++) {
            u32 s = dir[i].start + k;
            if (!bm_test(s)) {
                console_puts("[dmfs-verify] unmarked sector ");
                dmfs_print_u32(s);
                console_puts("\n");
                return XHG_EIO;
            }
        }
        for (u32 j = 0; j < i; j++) {
            if (!dir[j].used)
                continue;
            u32 js = (dir[j].size + 511) / 512;
            if (js == 0)
                js = 1;
            u32 a0 = dir[i].start, a1 = dir[i].start + sectors;
            u32 b0 = dir[j].start, b1 = dir[j].start + js;
            if (a0 < b1 && b0 < a1) {
                console_puts("[dmfs-verify] overlap at ");
                dmfs_print_u32(a0);
                console_puts("\n");
                return XHG_EIO;
            }
        }
        allocated += sectors;
    }
    u32 bm = dmfs_bitmap_used();
    if (bm != allocated) {
        console_puts("[dmfs-verify] bitmap mismatch bm=");
        dmfs_print_u32(bm);
        console_puts(" alloc=");
        dmfs_print_u32(allocated);
        console_puts("\n");
        return XHG_EIO;
    }
    return XHG_OK;
}

/* V1.16: compact all used files to the low end of the data area. Files are
 * processed in ascending start order; each file is read into a RAM buffer
 * first, its old run freed, then written to the growing prefix cursor. The
 * destination cursor never overlaps an unprocessed source, so the move is
 * safe. After compaction the used sectors form one contiguous prefix and
 * free space is one tail run; the bitmap is rebuilt from scratch. Returns
 * XHG_OK or XHG_EIO on a disk error. */
i32 dmfs_defrag(void)
{
    dmfs_lock();
    i32 order[DMFS_MAX_FILES];
    u32 n = 0;
    for (u32 i = 0; i < DMFS_MAX_FILES; i++) {
        if (dir[i].used && dir[i].start != 0)
            order[n++] = (i32)i;
    }
    /* Insertion sort by current start (ascending). */
    for (u32 a = 1; a < n; a++) {
        i32 key = order[a];
        u32 b = a;
        while (b > 0 && dir[order[b - 1]].start > dir[key].start) {
            order[b] = order[b - 1];
            b--;
        }
        order[b] = key;
    }

    static u8 defrag_buf[4096];
    u32 cursor = DMFS_DATA_START;
    for (u32 k = 0; k < n; k++) {
        i32 idx = order[k];
        u32 sectors = (dir[idx].size + 511) / 512;
        if (sectors == 0)
            sectors = 1;
        /* Read the whole file into RAM before touching its old run. */
        for (u32 s = 0; s < sectors; s++) {
            if (ata_read_sectors(dir[idx].start + s, 1, defrag_buf + s * 512) != XHG_OK) {
                dmfs_unlock();
                return XHG_EIO;
            }
        }
        dmfs_free_run(dir[idx].start, sectors);
        for (u32 s = 0; s < sectors; s++) {
            if (ata_write_sectors(cursor + s, 1, defrag_buf + s * 512) != XHG_OK) {
                dmfs_unlock();
                return XHG_EIO;
            }
        }
        dir[idx].start = cursor;
        cursor += sectors;
    }

    /* Rebuild the bitmap: clear all bits, set the compacted prefix. */
    for (u32 i = 0; i < sizeof(bitmap); i++)
        bitmap[i] = 0;
    for (u32 k = 0; k < n; k++) {
        i32 idx = order[k];
        u32 sectors = (dir[idx].size + 511) / 512;
        if (sectors == 0)
            sectors = 1;
        for (u32 s = 0; s < sectors; s++)
            bm_set(dir[idx].start + s);
    }
    dmfs_next_free = cursor;
    dmfs_flush_dir();
    dmfs_flush_bitmap();
    dmfs_flush_sb();
    dmfs_unlock();
    return XHG_OK;
}
