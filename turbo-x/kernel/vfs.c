/* VFS wrapper around the MFS skeleton. File descriptors are MFS index + 1.
 * V1.2: open() honors O_CREAT and returns XHG_ENOENT for a missing file;
 * write() is wired to the user FWRITE syscall. */
#include "xhg.h"

i32 mfs_create(const char *path);
i32 mfs_lookup(const char *path);
i32 mfs_read(i32 fd, void *buf, u64 len);
i32 mfs_write(i32 fd, const void *buf, u64 len);
void mfs_list(void);

i32 vfs_open(const char *path, u32 flags)
{
    if (!path)
        return XHG_EFAULT;

    i32 idx = mfs_lookup(path);
    if (idx >= 0)
        return idx + 1;

    if (flags & XHG_O_CREAT) {
        i32 created = mfs_create(path);
        if (created < 0)
            return created;
        return created + 1;
    }
    return XHG_ENOENT;
}

i32 vfs_read(i32 fd, void *buf, u64 len)
{
    if (fd <= 0)
        return XHG_EINVAL;
    return mfs_read(fd - 1, buf, len);
}

i32 vfs_write(i32 fd, const void *buf, u64 len)
{
    if (fd <= 0)
        return XHG_EINVAL;
    return mfs_write(fd - 1, buf, len);
}

i32 vfs_close(i32 fd)
{
    if (fd <= 0)
        return XHG_EINVAL;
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
    mfs_list();
}
