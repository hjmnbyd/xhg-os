/* Minimal freestanding string helpers for the Turbo X kernel. */
#include "xhg.h"

u64 xhg_strlen(const char *s)
{
    u64 n = 0;
    if (!s)
        return 0;
    while (s[n])
        n++;
    return n;
}

i32 xhg_strcmp(const char *a, const char *b)
{
    if (!a || !b)
        return a == b ? 0 : -1;
    while (*a && *b) {
        if (*a != *b)
            return (u8)*a - (u8)*b;
        a++;
        b++;
    }
    return (u8)*a - (u8)*b;
}

char *xhg_strncpy(char *dst, const char *src, u64 cap)
{
    if (!dst || cap == 0)
        return dst;
    u64 i = 0;
    if (src) {
        for (; i + 1 < cap && src[i]; i++)
            dst[i] = src[i];
    }
    dst[i] = '\0';
    return dst;
}

void *xhg_memcpy(void *dst, const void *src, u64 len)
{
    u8 *d = (u8 *)dst;
    const u8 *s = (const u8 *)src;
    for (u64 i = 0; i < len; i++)
        d[i] = s[i];
    return dst;
}
