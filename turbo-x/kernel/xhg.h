/* XHG Turbo X — native 64-bit kernel public definitions.
 * This tree intentionally does not provide a Linux system-call ABI layer.
 */
#pragma once

typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned int   u32;
typedef unsigned long  u64;
typedef signed char    i8;
typedef short          i16;
typedef int            i32;
typedef long           i64;

#define XHG_VERSION_MAJOR 0
#define XHG_VERSION_MINOR 3
#define XHG_VERSION_STRING "XHG Turbo X V0.3"

/* Native XHG64 kernel result codes. Negative values are errors. */
typedef enum {
    XHG_OK     = 0,
    XHG_EINVAL = -1,
    XHG_EFAULT = -2,
    XHG_ENOSYS = -3,
    XHG_EPERM  = -4,
    XHG_ERANGE = -5
} xhg_err_t;

/* Native XHG64 system-call identifiers. These are not Linux call numbers. */
#define XHG_SYS_EXIT    1
#define XHG_SYS_WRITE   2
#define XHG_SYS_VERSION 3
#define XHG_SYS_YIELD   4
#define XHG_SYS_TICKS   5
#define XHG_SYS_NR_MAX  XHG_SYS_TICKS

/* console.c */
void console_init(void);
void console_putc(char c);
void console_puts(const char *s);
u64  console_write(const char *s, u64 len);

/* syscall.c */
u64 xhg_syscall(u64 nr, u64 a1, u64 a2, u64 a3, u64 a4, u64 a5, u64 a6);

/* main.c */
extern volatile u64 xhg_ticks;
extern i32          xhg_exit_code;
void kmain(void);
