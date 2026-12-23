/* In-memory file system skeleton for Turbo X. */
#include "xhg.h"

struct mfs_file {
    char name[32];
    u8   data[XHG_FILE_DATA];
    u32  size;
    i32  used;
};

static struct mfs_file files[XHG_MAX_FILES];

/* V1.24: offset-aware read/write, defined below; wrappers call them. */
i32 mfs_read_at(i32 fd, void *buf, u64 len, u64 off);
i32 mfs_write_at(i32 fd, const void *buf, u64 len, u64 off);

/* V1.2: look up an existing file by name; returns MFS index or -1. */
i32 mfs_lookup(const char *path)
{
    if (!path)
        return -1;
    for (u32 i = 0; i < XHG_MAX_FILES; i++) {
        if (files[i].used && xhg_strcmp(files[i].name, path) == 0)
            return (i32)i;
    }
    return -1;
}

i32 mfs_create(const char *path)
{
    if (!path || xhg_strlen(path) == 0)
        return XHG_EINVAL;
    if (mfs_lookup(path) >= 0)
        return XHG_OK;

    for (u32 i = 0; i < XHG_MAX_FILES; i++) {
        if (!files[i].used) {
            xhg_strncpy(files[i].name, path, sizeof(files[i].name));
            files[i].size = 0;
            files[i].used = 1;
            return (i32)i;
        }
    }
    return XHG_ERANGE;
}

i32 mfs_write(i32 fd, const void *buf, u64 len)
{
    return mfs_write_at(fd, buf, len, 0);
}

i32 mfs_read(i32 fd, void *buf, u64 len)
{
    return mfs_read_at(fd, buf, len, 0);
}

/* V1.24: read/write at a byte offset for per-fd file position. */
i32 mfs_read_at(i32 fd, void *buf, u64 len, u64 off)
{
    if (fd < 0 || fd >= (i32)XHG_MAX_FILES || !files[fd].used || !buf)
        return XHG_EINVAL;
    if (off >= files[fd].size)
        return 0;
    u64 avail = files[fd].size - off;
    if (len > avail)
        len = avail;
    xhg_memcpy(buf, files[fd].data + off, len);
    return (i32)len;
}

i32 mfs_write_at(i32 fd, const void *buf, u64 len, u64 off)
{
    if (fd < 0 || fd >= (i32)XHG_MAX_FILES || !files[fd].used || !buf)
        return XHG_EINVAL;
    if (off + len > XHG_FILE_DATA)
        return XHG_ERANGE;
    xhg_memcpy(files[fd].data + off, buf, len);
    if (off + len > files[fd].size)
        files[fd].size = (u32)(off + len);
    return (i32)len;
}

u32 mfs_size(i32 fd)
{
    if (fd < 0 || fd >= (i32)XHG_MAX_FILES || !files[fd].used)
        return 0;
    return files[fd].size;
}

/* V1.6: delete an in-memory file. Returns XHG_ENOENT when absent. */
i32 mfs_unlink(const char *path)
{
    if (!path)
        return XHG_EINVAL;
    i32 idx = mfs_lookup(path);
    if (idx < 0)
        return XHG_ENOENT;
    files[idx].used = 0;
    files[idx].size = 0;
    files[idx].name[0] = '\0';
    return XHG_OK;
}

void mfs_list(void)
{
    for (u32 i = 0; i < XHG_MAX_FILES; i++) {
        if (files[i].used) {
            console_puts("  ");
            console_puts(files[i].name);
            console_puts("\n");
        }
    }
}
