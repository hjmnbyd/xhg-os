/* VFS wrapper around the MFS skeleton. File descriptors are 1-based indices
 * into a small fd table; each fd records whether it backs the disk MFS or the
 * in-memory MFS. V1.2: open() honors O_CREAT and returns XHG_ENOENT for a
 * missing file; write() is wired to the user FWRITE syscall.
 * V1.7: when the disk MFS is mounted, OPEN/READ/FWRITE/CLOSE route to dmfs so
 * ring-3 user programs can persist files to disk across reboots. */
#include "xhg.h"

i32 mfs_create(const char *path);
i32 mfs_lookup(const char *path);
i32 mfs_read(i32 fd, void *buf, u64 len);
i32 mfs_write(i32 fd, const void *buf, u64 len);
i32 mfs_read_at(i32 fd, void *buf, u64 len, u64 off);
i32 mfs_write_at(i32 fd, const void *buf, u64 len, u64 off);
u32 mfs_size(i32 fd);
void mfs_list(void);

/* V1.20: fd tables are per-process (see uproc.c). Kernel context (no running
 * user process) falls back to this static table so vfs_open stays callable. */
static struct vfs_fd kfds[VFS_MAX_FD];

/* V1.25: file-level open reference table. One entry per distinct backing file
 * (disk+idx); refs counts how many live fds open it. Multiple opens of the
 * same file share one entry, so closing one fd does not drop the file while
 * another open remains. */
static struct vfs_ref vfs_refs[VFS_REF_MAX];

/* V1.26: distinct-file budget (ref-table entries). Defaults to the ref-table
 * ceiling; the AUTO test harness lowers it to exercise the rejection path. */
static u32 vfs_file_budget = VFS_GLOBAL_FILE_MAX;

static struct vfs_fd *current_table(void)
{
    struct vfs_fd *t = uproc_fd_table();
    return t ? t : kfds;
}

/* V1.25: increment the refcount of a backing file; allocate a new entry if
 * this is the first open. Returns XHG_OK or XHG_ENOMEM when the ref table is
 * full. */
i32 vfs_ref_inc(int disk, i32 idx)
{
    for (int i = 0; i < VFS_REF_MAX; i++) {
        if (vfs_refs[i].used && vfs_refs[i].disk == disk && vfs_refs[i].idx == idx) {
            vfs_refs[i].refs++;
            return XHG_OK;
        }
    }
    for (int i = 0; i < VFS_REF_MAX; i++) {
        if (!vfs_refs[i].used) {
            vfs_refs[i].used = 1;
            vfs_refs[i].disk = disk;
            vfs_refs[i].idx = idx;
            vfs_refs[i].refs = 1;
            return XHG_OK;
        }
    }
    return XHG_ENOMEM;
}

/* V1.25: decrement the refcount; free the entry at zero. Returns XHG_EINVAL
 * if no matching entry exists. */
i32 vfs_ref_dec(int disk, i32 idx)
{
    for (int i = 0; i < VFS_REF_MAX; i++) {
        if (vfs_refs[i].used && vfs_refs[i].disk == disk && vfs_refs[i].idx == idx) {
            if (vfs_refs[i].refs > 0)
                vfs_refs[i].refs--;
            if (vfs_refs[i].refs == 0) {
                vfs_refs[i].used = 0;
                vfs_refs[i].disk = 0;
                vfs_refs[i].idx = 0;
            }
            return XHG_OK;
        }
    }
    return XHG_EINVAL;
}

/* V1.25: current refcount of a backing file (0 if not open). */
u32 vfs_ref_count(int disk, i32 idx)
{
    for (int i = 0; i < VFS_REF_MAX; i++) {
        if (vfs_refs[i].used && vfs_refs[i].disk == disk && vfs_refs[i].idx == idx)
            return vfs_refs[i].refs;
    }
    return 0;
}

/* V1.25: release every ref held by a process table. Used on process exit where
 * the table is cleared directly without per-fd vfs_close. */
void vfs_ref_release_table(struct vfs_fd *tab)
{
    if (!tab)
        return;
    for (int i = 0; i < VFS_MAX_FD; i++) {
        if (tab[i].used)
            vfs_ref_dec(tab[i].disk, tab[i].idx);
    }
}

/* V1.25: refcount of the backing file behind a live fd; negative XHG code if
 * the fd is invalid or closed. */
i32 vfs_fd_refcount(i32 fd)
{
    if (fd <= 0 || fd > VFS_MAX_FD)
        return XHG_EINVAL;
    struct vfs_fd *f = &current_table()[fd - 1];
    if (!f->used)
        return XHG_EINVAL;
    return (i32)vfs_ref_count(f->disk, f->idx);
}

/* V1.25: ref table consistency: no duplicate backing, refs never zero. */
i32 vfs_ref_verify(void)
{
    for (int i = 0; i < VFS_REF_MAX; i++) {
        if (!vfs_refs[i].used)
            continue;
        if (vfs_refs[i].disk != 0 && vfs_refs[i].disk != 1)
            return XHG_EIO;
        if (vfs_refs[i].idx < 0)
            return XHG_EIO;
        if (vfs_refs[i].refs == 0)
            return XHG_EIO;
        for (int j = i + 1; j < VFS_REF_MAX; j++) {
            if (vfs_refs[j].used && vfs_refs[j].disk == vfs_refs[i].disk &&
                vfs_refs[j].idx == vfs_refs[i].idx)
                return XHG_EIO;
        }
    }
    return XHG_OK;
}

/* V1.25: every ref entry is released (no leaked open file after exit). */
i32 vfs_ref_all_free(void)
{
    for (int i = 0; i < VFS_REF_MAX; i++) {
        if (vfs_refs[i].used)
            return XHG_EIO;
    }
    return XHG_OK;
}

/* V1.23: total live fds across all per-process tables plus the kernel
 * fallback table. Scanned on every alloc so the count never drifts. */
u32 vfs_global_used(void)
{
    u32 n = uproc_fd_global_used();
    for (int i = 0; i < VFS_MAX_FD; i++) {
        if (kfds[i].used)
            n++;
    }
    return n;
}

/* V1.26: number of distinct backing files currently open (live ref entries). */
u32 vfs_global_files_used(void)
{
    u32 n = 0;
    for (int i = 0; i < VFS_REF_MAX; i++) {
        if (vfs_refs[i].used)
            n++;
    }
    return n;
}

/* V1.26: lower the distinct-file budget (clamped to the ref-table ceiling). */
void vfs_set_file_budget(u32 n)
{
    if (n > VFS_REF_MAX)
        n = VFS_REF_MAX;
    vfs_file_budget = n;
}

/* V1.26: XHG_SYS_FILES handler — current distinct-file count. */
u32 vfs_files_used(void)
{
    return vfs_global_files_used();
}

static i32 vfs_alloc_fd(struct vfs_fd *tab, int disk, i32 idx)
{
    /* V1.22: honor the process's configurable fd cap (uproc_fd_limit returns
     * VFS_MAX_FD in kernel context). Count live slots first; reject with
     * EMFILE once the cap is reached, even if a slot is free. */
    u32 used = 0;
    for (int i = 0; i < VFS_MAX_FD; i++) {
        if (tab[i].used)
            used++;
    }
    if (used >= uproc_fd_limit())
        return XHG_EMFILE;
    /* V1.23: system-wide budget. Even when this process is under its own cap,
     * once the global pool is exhausted every open returns EMFILE. */
    if (vfs_global_used() >= VFS_GLOBAL_FD_MAX)
        return XHG_EMFILE;
    /* V1.26: distinct-file budget. Only a brand-new backing file (no existing
     * ref entry) consumes a file slot; reopening an already-open file shares
     * its ref entry and is allowed even when the file budget is full. */
    if (vfs_ref_count(disk, idx) == 0 &&
        vfs_global_files_used() >= vfs_file_budget)
        return XHG_EMFILE;
    for (int i = 0; i < VFS_MAX_FD; i++) {
        if (!tab[i].used) {
            /* V1.25: count this open against the file-level ref table; if the
             * ref table is full, roll back and report EMFILE. */
            if (vfs_ref_inc(disk, idx) != XHG_OK)
                return XHG_EMFILE;
            tab[i].used = 1;
            tab[i].disk = disk;
            tab[i].idx = idx;
            tab[i].pos = 0;
            return i + 1;
        }
    }
    /* V1.21: the per-process fd table is full; report EMFILE (too many open
     * files) rather than a generic out-of-memory error. */
    return XHG_EMFILE;
}

i32 vfs_open(const char *path, u32 flags)
{
    if (!path)
        return XHG_EFAULT;

    struct vfs_fd *tab = current_table();

    /* V1.7: disk MFS takes precedence when mounted. */
    if (dmfs_is_mounted()) {
        i32 idx = dmfs_lookup(path);
        if (idx >= 0)
            return vfs_alloc_fd(tab, 1, idx);
        if (flags & XHG_O_CREAT) {
            i32 created = dmfs_create(path);
            if (created < 0)
                return created;
            return vfs_alloc_fd(tab, 1, created);
        }
        return XHG_ENOENT;
    }

    i32 idx = mfs_lookup(path);
    if (idx >= 0)
        return vfs_alloc_fd(tab, 0, idx);

    if (flags & XHG_O_CREAT) {
        i32 created = mfs_create(path);
        if (created < 0)
            return created;
        return vfs_alloc_fd(tab, 0, created);
    }
    return XHG_ENOENT;
}

i32 vfs_read(i32 fd, void *buf, u64 len)
{
    if (fd <= 0 || fd > VFS_MAX_FD)
        return XHG_EINVAL;
    struct vfs_fd *f = &current_table()[fd - 1];
    if (!f->used)
        return XHG_EINVAL;
    int disk = f->disk;
    i32 idx = f->idx;
    u64 off = f->pos;
    i32 r;
    if (disk)
        r = dmfs_read_at(idx, buf, len, off);
    else
        r = mfs_read_at(idx, buf, len, off);
    if (r > 0)
        f->pos += (u32)r;
    return r;
}

i32 vfs_write(i32 fd, const void *buf, u64 len)
{
    if (fd <= 0 || fd > VFS_MAX_FD)
        return XHG_EINVAL;
    struct vfs_fd *f = &current_table()[fd - 1];
    if (!f->used)
        return XHG_EINVAL;
    int disk = f->disk;
    i32 idx = f->idx;
    u64 off = f->pos;
    i32 r;
    if (disk)
        r = dmfs_write_at(idx, buf, len, off);
    else
        r = mfs_write_at(idx, buf, len, off);
    if (r > 0)
        f->pos += (u32)r;
    return r;
}

/* V1.24: seek the per-open file position. whence: 0=SET, 1=CUR, 2=END.
 * Returns the new absolute offset, or a negative XHG code. */
i32 vfs_seek(i32 fd, i64 off, u32 whence)
{
    if (fd <= 0 || fd > VFS_MAX_FD)
        return XHG_EINVAL;
    struct vfs_fd *f = &current_table()[fd - 1];
    if (!f->used)
        return XHG_EINVAL;
    i64 base = 0;
    if (whence == XHG_SEEK_END) {
        base = f->disk ? (i64)dmfs_entry_size(f->idx) : (i64)mfs_size(f->idx);
    }
    i64 np;
    if (whence == XHG_SEEK_SET)
        np = off;
    else if (whence == XHG_SEEK_CUR)
        np = (i64)f->pos + off;
    else if (whence == XHG_SEEK_END)
        np = base + off;
    else
        return XHG_EINVAL;
    if (np < 0)
        return XHG_EINVAL;
    f->pos = (u32)np;
    return (i32)np;
}

i32 vfs_close(i32 fd)
{
    if (fd <= 0 || fd > VFS_MAX_FD)
        return XHG_EINVAL;
    struct vfs_fd *f = &current_table()[fd - 1];
    if (!f->used)
        return XHG_EINVAL;
    /* V1.25: release the file-level ref before clearing the slot. */
    vfs_ref_dec(f->disk, f->idx);
    f->used = 0;
    f->disk = 0;
    f->idx = 0;
    f->pos = 0;
    return XHG_OK;
}

/* V1.20: consistency check across all per-process tables and the kernel
 * fallback table. */
i32 vfs_verify(void)
{
    if (uproc_fd_verify_all() != XHG_OK)
        return XHG_EIO;
    for (int i = 0; i < VFS_MAX_FD; i++) {
        if (!kfds[i].used)
            continue;
        if (kfds[i].disk != 0 && kfds[i].disk != 1)
            return XHG_EIO;
        if (kfds[i].idx < 0)
            return XHG_EIO;
    }
    return XHG_OK;
}

/* V1.20: every per-process table and the kernel fallback table are empty. */
i32 vfs_all_free(void)
{
    if (uproc_fd_all_free() != XHG_OK)
        return XHG_EIO;
    for (int i = 0; i < VFS_MAX_FD; i++) {
        if (kfds[i].used)
            return XHG_EIO;
    }
    return XHG_OK;
}

/* V1.6: unlink a path. When the disk MFS is mounted, delete there (freeing
 * its sectors); otherwise fall back to the in-memory MFS. */
i32 vfs_unlink(const char *path)
{
    if (!path)
        return XHG_EFAULT;
    if (dmfs_is_mounted()) {
        i32 idx = dmfs_lookup(path);
        if (idx < 0)
            return XHG_ENOENT;
        return dmfs_unlink(idx);
    }
    return mfs_unlink(path);
}

void vfs_list(void)
{
    if (dmfs_is_mounted())
        dmfs_list();
    else
        mfs_list();
}
