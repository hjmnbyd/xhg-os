/* ELF64 loader for the V1.0 ring-3 milestone.
 *
 * V0.4/V0.9 only validated the ELF header and returned the entry. V1.0 parses
 * program headers, maps each PT_LOAD segment into the user address space with
 * its permissions, copies file bytes, zero-fills bss, and returns the entry.
 */
#include "xhg.h"

#define PT_LOAD 1

struct elf64_phdr {
    u32 p_type;
    u32 p_flags;
    u64 p_offset;
    u64 p_vaddr;
    u64 p_paddr;
    u64 p_filesz;
    u64 p_memsz;
    u64 p_align;
};

/* ELF64 header fields we need (offsets in bytes). */
#define EHDR_E_ENTRY   24
#define EHDR_E_PHOFF   32
#define EHDR_E_PHENT   54
#define EHDR_E_PHNUM   56

/* Validate the ELF64/x86-64 header and return the entry point, or a negative
 * XHG error code. Used by the shell/loader path. */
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
    xhg_memcpy(&entry, h + EHDR_E_ENTRY, sizeof(entry));
    return entry;
}

/* V1.0: load a user ELF into the user address space. Returns the entry point
 * on success, or a negative XHG error code. */
u64 elf_load_user(const void *image, u64 size)
{
    if (!image || size < 64)
        return (u64)XHG_EFAULT;

    const u8 *h = (const u8 *)image;
    if (h[0] != 0x7F || h[1] != 'E' || h[2] != 'L' || h[3] != 'F')
        return (u64)XHG_EFAULT;
    if (h[4] != 2)
        return (u64)XHG_EFAULT;

    u16 machine;
    xhg_memcpy(&machine, h + 18, sizeof(machine));
    if (machine != 62)
        return (u64)XHG_EFAULT;

    u64 entry;
    xhg_memcpy(&entry, h + EHDR_E_ENTRY, sizeof(entry));

    u64 phoff;
    u16 phentsize, phnum;
    xhg_memcpy(&phoff, h + EHDR_E_PHOFF, sizeof(phoff));
    xhg_memcpy(&phentsize, h + EHDR_E_PHENT, sizeof(phentsize));
    xhg_memcpy(&phnum, h + EHDR_E_PHNUM, sizeof(phnum));

    if (phentsize < sizeof(struct elf64_phdr) || phnum == 0)
        return (u64)XHG_EFAULT;

    for (u16 i = 0; i < phnum; i++) {
        const struct elf64_phdr *ph =
            (const struct elf64_phdr *)(h + phoff + (u64)i * phentsize);
        if (ph->p_type != PT_LOAD)
            continue;

        u64 pages = (ph->p_memsz + 4095) / 4096;
        u64 phys = vm_alloc_phys(pages);
        if (!phys)
            return (u64)XHG_ENOMEM;

        /* Map with U/S; W and X per segment flags. */
        u32 flags = 0;
        if (ph->p_flags & 2) flags |= PTE_RW;       /* PF_W */
        if (!(ph->p_flags & 1)) flags |= PTE_XD;    /* no PF_X -> non-exec */
        i32 rc = vm_map_user(ph->p_vaddr, phys, pages, flags);
        if (rc != XHG_OK)
            return (u64)rc;

        /* Copy file bytes into the physical page; zero-fill bss remainder. */
        u8 *dst = (u8 *)phys;
        if (ph->p_filesz > 0) {
            if (ph->p_offset + ph->p_filesz > size)
                return (u64)XHG_EFAULT;
            xhg_memcpy(dst, h + ph->p_offset, ph->p_filesz);
        }
        for (u64 k = ph->p_filesz; k < ph->p_memsz; k++)
            dst[k] = 0;
    }

    return entry;
}

/* V1.1: load a user ELF into a specific process address space (pml4_phys).
 * Same segment parsing as elf_load_user, but maps into the given PML4. */
u64 elf_load_user_in(u64 pml4_phys, const void *image, u64 size)
{
    if (!image || size < 64 || !pml4_phys)
        return (u64)XHG_EFAULT;

    const u8 *h = (const u8 *)image;
    if (h[0] != 0x7F || h[1] != 'E' || h[2] != 'L' || h[3] != 'F')
        return (u64)XHG_EFAULT;
    if (h[4] != 2)
        return (u64)XHG_EFAULT;

    u16 machine;
    xhg_memcpy(&machine, h + 18, sizeof(machine));
    if (machine != 62)
        return (u64)XHG_EFAULT;

    u64 entry;
    xhg_memcpy(&entry, h + EHDR_E_ENTRY, sizeof(entry));

    u64 phoff;
    u16 phentsize, phnum;
    xhg_memcpy(&phoff, h + EHDR_E_PHOFF, sizeof(phoff));
    xhg_memcpy(&phentsize, h + EHDR_E_PHENT, sizeof(phentsize));
    xhg_memcpy(&phnum, h + EHDR_E_PHNUM, sizeof(phnum));

    if (phentsize < sizeof(struct elf64_phdr) || phnum == 0)
        return (u64)XHG_EFAULT;

    for (u16 i = 0; i < phnum; i++) {
        const struct elf64_phdr *ph =
            (const struct elf64_phdr *)(h + phoff + (u64)i * phentsize);
        if (ph->p_type != PT_LOAD)
            continue;

        u64 pages = (ph->p_memsz + 4095) / 4096;
        u64 phys = vm_alloc_phys(pages);
        if (!phys)
            return (u64)XHG_ENOMEM;

        u32 flags = 0;
        if (ph->p_flags & 2) flags |= PTE_RW;
        if (!(ph->p_flags & 1)) flags |= PTE_XD;
        i32 rc = vm_map_user_in(pml4_phys, ph->p_vaddr, phys, pages, flags);
        if (rc != XHG_OK)
            return (u64)rc;

        u8 *dst = (u8 *)phys;
        if (ph->p_filesz > 0) {
            if (ph->p_offset + ph->p_filesz > size)
                return (u64)XHG_EFAULT;
            xhg_memcpy(dst, h + ph->p_offset, ph->p_filesz);
        }
        for (u64 k = ph->p_filesz; k < ph->p_memsz; k++)
            dst[k] = 0;
    }

    return entry;
}
