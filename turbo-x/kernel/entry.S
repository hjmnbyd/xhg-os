/* XHG Turbo X — 64-bit kernel entry.
 * The boot stage enters long mode and transfers control to entry64_c.
 */
.text
.globl entry64_c
.extern kmain

entry64_c:
    mov $0x4504000, %rsp
    xor %rbp, %rbp
    call kmain

1:
    cli
    hlt
    jmp 1b
