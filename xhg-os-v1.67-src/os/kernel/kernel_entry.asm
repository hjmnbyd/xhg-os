; ============================================================
; MiniOS v0.3 — C 内核入口
; stage2 进入 64 位后跳到这里（链接地址 0x10000）。
; 任务：立好栈，把控制权交给 C 的 kmain。
; ============================================================

[bits 64]

extern kmain

global entry64_c
entry64_c:
    mov rsp, 0x1504000      ; v1.67：栈跟内核搬进 16MB 区（BSS 红线 5MB：
                            ; __bss_end ≤ 0x1500000，栈顶 0x1504000，
                            ; 往下 16KB 不碰 BSS；stage2 细页表映射到
                            ; 0x1508000。AP 栈仍在低内存 0x9F000）
    mov rbp, 0

    call kmain              ; 进入 C 世界

.hang:
    cli
    hlt
    jmp .hang
