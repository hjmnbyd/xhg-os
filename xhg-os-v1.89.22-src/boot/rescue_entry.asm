; ============================================================
; XHG OS v1.64 — 救援内核入口（64 位）
; stage2 切完长模式后跳到这里（链接地址 0x6000，恒等映射）。
; 跟主内核完全独立：自己立栈、自己清 BSS，然后进 C 的救援台。
; ============================================================

[bits 64]

extern rescue_main
extern r_bss_start, r_bss_end

global rescue_entry
rescue_entry:
    mov rsp, 0x7C00          ; 栈：引导扇区上方（rescue 镜像顶到 0x77FF）

    ; --- 清 BSS（v1.60 教训：不能赌冷启动零页） ---
    mov rdi, r_bss_start
    mov rcx, r_bss_end
    sub rcx, rdi
    shr rcx, 3
    xor eax, eax
    cld
    rep stosq

    call rescue_main         ; 进 C 救援台（不返回）

.hang:
    cli
    hlt
    jmp .hang
