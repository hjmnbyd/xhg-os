/* ELF64 header validation skeleton. Segment mapping and ring-3 stack setup
 * are implemented with the user-loader milestone. */
#include "xhg.h"

u64 elf_load(const void *image, u64 size)
{
    if (!image || size < 64)
        return (u64)XHG_EFAULT;

    const u8 *h = (const u8 *)image;
    if (h[0] != 0x7F || h[1] != 'E' || h[2] != 'L' || h[3] != 'F')
        return (u64)XHG_EFAULT;
    if (h[4] != 2) /* ELFCLASS64 */
        return (u64)XHG_EFAULT;

    u16 machine;
    xhg_memcpy(&machine, h + 18, sizeof(machine));
    if (machine != 62) /* EM_X86_64 */
        return (u64)XHG_EFAULT;

    u64 entry;
    xhg_memcpy(&entry, h + 24, sizeof(entry));
    return entry;
}
