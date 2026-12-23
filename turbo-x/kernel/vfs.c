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
void mfs_list(void);

#define VFS_MAX_FD 16

struct vfs_fd {
    int used;
    int disk;   /* 1 = disk MFS (dmfs), 0 = in-memory MFS */
    i32 idx;    /* index into the backing MFS */
};

static struct vfs_fd fds[VFS_MAX_FD];

/* V1.19: fd table spinlock. vfs_alloc_fd scans for a free slot and marks it;
 * a tick preempting between scan and mark could hand the same slot to two
 * processes. cli/sti makes scan+mark atomic; read/write/close snapshot or
 * clear the slot under the same lock. */
static volatile int vfs_lock_held = 0;
static void vfs_lock(void)
{
    asm volatile("cli");
    while (vfs_lock_held) { }
    vfs_lock_held = 1;
}
static void vfs_unlock(void)
{
    vfs_lock_held = 0;
    asm volatile("sti");
}

static i32 vfs_alloc_fd(int disk, i32 idx)
{
    vfs_lock();
    for (int i = 0; i < VFS_MAX_FD; i++) {
        if (!fds[i].used) {
            fds[i].used = 1;
            fds[i].disk = disk;
            fds[i].idx = idx;
            vfs_unlock();
            return i + 1;
        }
    }
    vfs_unlock();
    return XHG_ENOMEM;
}

i32 vfs_open(const char *path, u32 flags)
{
    if (!path)
        return XHG_EFAULT;

    /* V1.7: disk MFS takes precedence when mounted. */
    if (dmfs_is_mounted()) {
        i32 idx = dmfs_lookup(path);
        if (idx >= 0)
            return vfs_alloc_fd(1, idx);
        if (flags & XHG_O_CREAT) {
            i32 created = dmfs_create(path);
            if (created < 0)
                return created;
            return vfs_alloc_fd(1, created);
        }
        return XHG_ENOENT;
    }

    i32 idx = mfs_lookup(path);
    if (idx >= 0)
        return vfs_alloc_fd(0, idx);

    if (flags & XHG_O_CREAT) {
        i32 created = mfs_create(path);
        if (created < 0)
            return created;
        return vfs_alloc_fd(0, created);
    }
    return XHG_ENOENT;
}

i32 vfs_read(i32 fd, void *buf, u64 len)
{
    if (fd <= 0 || fd > VFS_MAX_FD)
        return XHG_EINVAL;
    vfs_lock();
    struct vfs_fd *f = &fds[fd - 1];
    if (!f->used) {
        vfs_unlock();
        return XHG_EINVAL;
    }
    int disk = f->disk;
    i32 idx = f->idx;
    vfs_unlock();
    if (disk)
        return dmfs_read(idx, buf, len);
    return mfs_read(idx, buf, len);
}

i32 vfs_write(i32 fd, const void *buf, u64 len)
{
    if (fd <= 0 || fd > VFS_MAX_FD)
        return XHG_EINVAL;
    vfs_lock();
    struct vfs_fd *f = &fds[fd - 1];
    if (!f->used) {
        vfs_unlock();
        return XHG_EINVAL;
    }
    int disk = f->disk;
    i32 idx = f->idx;
    vfs_unlock();
    if (disk)
        return dmfs_write(idx, buf, len);
    return mfs_write(idx, buf, len);
}

i32 vfs_close(i32 fd)
{
    if (fd <= 0 || fd > VFS_MAX_FD)
        return XHG_EINVAL;
    vfs_lock();
    struct vfs_fd *f = &fds[fd - 1];
    if (!f->used) {
        vfs_unlock();
        return XHG_EINVAL;
    }
    f->used = 0;
    f->disk = 0;
    f->idx = 0;
    vfs_unlock();
    return XHG_OK;
}

/* V1.19: fd table consistency check. Used slots must carry a valid backing
 * (disk 0/1, idx >= 0) and no two used slots may share the same backing. */
i32 vfs_verify(void)
{
    vfs_lock();
    for (int i = 0; i < VFS_MAX_FD; i++) {
        if (!fds[i].used)
            continue;
        if (fds[i].disk != 0 && fds[i].disk != 1) {
            vfs_unlock();
            return XHG_EIO;
        }
        if (fds[i].idx < 0) {
            vfs_unlock();
            return XHG_EIO;
        }
        for (int j = i + 1; j < VFS_MAX_FD; j++) {
            if (fds[j].used && fds[j].disk == fds[i].disk && fds[j].idx == fds[i].idx) {
                vfs_unlock();
                return XHG_EIO;
            }
        }
    }
    vfs_unlock();
    return XHG_OK;
}

/* V1.19: return XHG_OK only when every fd slot is free (no leaked fd). */
i32 vfs_all_free(void)
{
    vfs_lock();
    for (int i = 0; i < VFS_MAX_FD; i++) {
        if (fds[i].used) {
            vfs_unlock();
            return XHG_EIO;
        }
    }
    vfs_unlock();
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
