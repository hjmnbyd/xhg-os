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

static i32 vfs_alloc_fd(int disk, i32 idx)
{
    for (int i = 0; i < VFS_MAX_FD; i++) {
        if (!fds[i].used) {
            fds[i].used = 1;
            fds[i].disk = disk;
            fds[i].idx = idx;
            return i + 1;
        }
    }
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
    struct vfs_fd *f = &fds[fd - 1];
    if (!f->used)
        return XHG_EINVAL;
    if (f->disk)
        return dmfs_read(f->idx, buf, len);
    return mfs_read(f->idx, buf, len);
}

i32 vfs_write(i32 fd, const void *buf, u64 len)
{
    if (fd <= 0 || fd > VFS_MAX_FD)
        return XHG_EINVAL;
    struct vfs_fd *f = &fds[fd - 1];
    if (!f->used)
        return XHG_EINVAL;
    if (f->disk)
        return dmfs_write(f->idx, buf, len);
    return mfs_write(f->idx, buf, len);
}

i32 vfs_close(i32 fd)
{
    if (fd <= 0 || fd > VFS_MAX_FD)
        return XHG_EINVAL;
    struct vfs_fd *f = &fds[fd - 1];
    if (!f->used)
        return XHG_EINVAL;
    f->used = 0;
    f->disk = 0;
    f->idx = 0;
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
