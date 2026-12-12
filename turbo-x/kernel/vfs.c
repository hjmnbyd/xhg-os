/* VFS wrapper around the MFS skeleton. File descriptors are MFS index + 1. */
#include "xhg.h"

i32 mfs_create(const char *path);
i32 mfs_read(i32 fd, void *buf, u64 len);
i32 mfs_write(i32 fd, const void *buf, u64 len);
void mfs_list(void);

i32 vfs_open(const char *path, u32 flags)
{
    (void)flags;
    i32 fd = mfs_create(path);
    if (fd < 0)
        return fd;
    return fd + 1;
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

void vfs_list(void)
{
    mfs_list();
}
