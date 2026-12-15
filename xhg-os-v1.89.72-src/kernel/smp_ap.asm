; ============================================================
; smp_ap.asm — AP 蹦床（v1.62 SMP 地基）
; 内核把它拷到物理 0x7000（4KB 对齐，SIPI 向量 7），INIT-SIPI
; 唤醒后 AP 从实模式 0700:0000 开始跑。干四件事：
;   1. 装 AP 自己的 GDT（自包含，就放这页里）
;   2. 开 PAE，CR3 指内核 PML4（0x1000，与 BSP 共用页表——
;      KASLR 的细页表映射也在里面，AP 看到的内核地址和 BSP 一致）
;   3. 开长模式 + 分页，走 32 位过渡跳 64 位
;   4. 换 AP 专用栈（0x9F000，EBDA 下方、BSP 栈 0x90000 上方），
;      跳进 C 入口 smp_ap_main——地址由内核拷贝后回填
;      （0xDEADC0DEDEADC0DE 占位符，内核按字节搜索替换）。
; 注意：这页在 KASLR 搬家区 [0x8000,0x31300) 之外，stage2 不会
;       把它搬走；vm_init 的细页恒等映射让它虚拟=物理。
; ============================================================

[org 0x7000]

[bits 16]
ap_start:
    cli
    xor ax, ax
    mov ds, ax
    mov ss, ax
    mov sp, 0x7C00              ; 临时实模式栈（boot 扇区上方，AP 独用）
    lgdt [ap_gdt_desc]

    mov eax, cr4
    or eax, 1 << 5              ; PAE
    or eax, 1 << 9              ; v1.89.42 OSFXSR——与 BSP 对齐（BSP CR4=0x220，
                                ; AP 蹦床旧码只给 0x20，SSE 指令在 AP 上 #UD）
    mov cr4, eax

    mov eax, 0x1000             ; 内核 PML4（与 BSP 共用）
    mov cr3, eax

    mov ecx, 0xC0000080
    rdmsr
    or eax, 1 << 8              ; EFER.LME
    or eax, 1 << 11             ; v1.89.41 EFER.NXE——用户 PTE 底座 UPT_DEFAULT
                                ; 自 v1.34 起带 NX 位，AP 不开 NXE 则 bit63
                                ; 成保留位：AP 碰任何用户页=PF e=0008 保留位
                                ; 违例（r1423_6/r2238_2 崩溃族签名，两案 CR2
                                ; 0x200039/0x3604b9 全落 NX 映射的 fork 领地）
    wrmsr

    mov eax, cr0
    and eax, 0x9FFFFFFF         ; v1.89.41 清 CD|NW——QEMU AP-INIT 默认关缓存，
                                ; 蹦床旧码 OR 上 PG|PE 后一直带着 CD|NW 跑
    or eax, (1 << 16)           ; v1.89.53 WP——BSP 在 vm_init 开了 CR0.WP
                                ; （vm.c「不开它内核态写只读页静默放行」），
                                ; AP 蹦床漏开：AP 的 ring 0 写只读页不触发
                                ; #PF 直接写穿——r1307 判读「普遍性野写」
                                ; 的完美通道，三缺口最后一块补齐
    or eax, (1 << 31) | (1 << 0) ; PG | PE
    mov cr0, eax

    jmp 0x08:ap_entry32         ; 0x08 = 32 位过渡代码段

[bits 32]
ap_entry32:
    mov eax, 0x10
    mov ds, eax
    mov es, eax
    mov ss, eax
    jmp 0x18:ap_entry64         ; 0x18 = 64 位代码段（L=1）

[bits 64]
ap_entry64:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov rsp, 0x9F000            ; AP 栈：EBDA(0x9FC00) 下方 3KB 空档
    mov rax, cr3                ; v1.89.42：重载 CR3 冲刷蹦机时代陈旧翻译——
    mov cr3, rax                ; 实模式/32 位过渡期走过的恒等低址翻译若留在
                                ; TLB 里，64 位期同 VA 换语义即吃陈旧账
    mov rax, [rel ap_entry_ptr] ; 内核回填的 C 入口（RIP 相对，拷到哪都对）
    jmp rax

; ------------------------------------------------------------
; AP 自带 GDT（与 stage2 的同款描述符）
; ------------------------------------------------------------
align 8
ap_gdt64:
    dq 0x0000000000000000       ; 空
    dq 0x00CF9A000000FFFF       ; 32 位过渡代码段（D=1, L=0）
    dq 0x00CF92000000FFFF       ; 数据段
    dq 0x00AF9A000000FFFF       ; 64 位代码段（L=1, D=0）
ap_gdt_end:

ap_gdt_desc:
    dw ap_gdt_end - ap_gdt64 - 1
    dd ap_gdt64                 ; 32 位基址（0x7000 页内，够用）

; ------------------------------------------------------------
; C 入口占位符——内核拷贝后按魔数搜索回填 smp_ap_main 地址
; ------------------------------------------------------------
align 8
ap_entry_ptr:
    dq 0xDEADC0DEDEADC0DE
