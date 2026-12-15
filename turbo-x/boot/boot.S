; ============================================================
; XHG Turbo X V0.9 — BIOS 第一阶段引导扇区（512 字节）
;
; 上电后 BIOS 把本扇区加载到 0x7C00 执行。任务：
;   1. 用 INT 13h AH=42h 把 kernel.bin 从 LBA 1 读到 0x0000:0x8000；
;   2. 建恒等映射页表（0-128MB，2MB 大页），开 PAE/LME/PG 进长模式；
;   3. 长模式下把内核从 0x8000 拷到链接地址 0x4000000，跳转 entry64_c。
;
; 内核链接 VMA=0x4000000，entry64_c 自己设置栈 0x4504000。
; 读盘地址沿用旧项目 v1.89.37 已在 QEMU TCG 验证成功的 0x0000:0x8000。
; ============================================================
[org 0x7C00]
[bits 16]

start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00
    mov [bootdrv], dl

    ; --- 查询驱动器几何（AH=08h），再用 CHS AH=02h 逐扇区读 kernel.bin ---
    mov dl, [bootdrv]
    mov ah, 0x08
    int 0x13
    jc disk_fail
    ; CH = 最大柱面低 8 位，DH = 最大磁头，CL 低 6 位 = 每道扇区数
    mov [geom_spt], cl
    mov [geom_heads], dh

    ; 从 LBA 1 起读 64 扇区（32KB）到 0x0000:0x8000，覆盖整个 kernel.bin
    mov si, 1              ; 当前 LBA
    mov di, 0x8000         ; 缓冲偏移
    mov cx, 64             ; 剩余扇区
.read_loop:
    push cx
    push si
    ; LBA -> CHS：sect = (lba % spt)+1, head = (lba/spt) % heads, cyl = lba/(spt*heads)
    mov ax, si
    xor dx, dx
    mov bl, [geom_spt]
    div bl                 ; AL = lba/spt, AH = lba%spt
    mov cl, ah
    inc cl                 ; 扇区号（1 起）
    xor ah, ah
    mov dl, [geom_heads]
    div dl                 ; AL = cyl, AH = head
    mov dh, ah             ; 磁头
    mov ch, al             ; 柱面低 8 位（QEMU 小镜像 <1024 柱面，高位为 0）
    mov ax, 0x0201         ; AH=02 读，AL=1 扇区
    mov bx, di             ; ES:BX = 缓冲
    xor dx, dx
    mov dl, [bootdrv]
    int 0x13
    jc disk_fail
    pop si
    pop cx
    add di, 512
    inc si
    dec cx
    jnz .read_loop

    ; --- 页表放在低地址（16 位偏移可寻址）：PML4@0x1000 PDPT@0x2000 PD@0x3000 ---
    mov di, 0x1000
    xor ax, ax
    mov cx, 0x2000          ; 清 0x1000-0x4FFF（8KB）
    rep stosw

    ; PML4[0] -> PDPT @ 0x2000
    mov dword [0x1000], 0x2000 | 0x03
    ; PDPT[0] -> PD @ 0x3000
    mov dword [0x2000], 0x3000 | 0x03

    ; PD[0..63]：恒等映射 0-128MB，2MB 大页（P|RW|PS）
    mov di, 0x3000
    xor ebx, ebx
    mov cx, 64
.fill_pd:
    mov eax, ebx
    or eax, 0x83
    mov [di], eax
    mov dword [di+4], 0
    add ebx, 0x200000
    add di, 8
    loop .fill_pd

    ; --- GDT 放在扇区数据区（见文件尾 gdt），lgdt 加载 ---
    lgdt [gdt_desc]

    ; --- 开 PAE ---
    mov eax, cr4
    or eax, 0x20
    mov cr4, eax

    ; CR3 = PML4 @ 0x1000
    mov eax, 0x1000
    mov cr3, eax

    ; EFER.LME = 1
    mov ecx, 0xC0000080
    rdmsr
    or eax, 0x100
    wrmsr

    ; --- 开分页 + 保护模式，进长模式（PE 必须先置，否则远跳被当实模式段）---
    mov eax, cr0
    or eax, 0x80000001
    mov cr0, eax

    ; 远跳转到 64 位代码段
    jmp 0x08:long_mode

[bits 64]
long_mode:
    ; 把内核从 0x8000 拷到链接地址 0x4000000（32KB）
    mov rsi, 0x8000
    mov rdi, 0x4000000
    mov rcx, 0x8000
    rep movsb

    ; 跳转 entry64_c（它自己设置栈）
    mov rax, 0x4000000
    jmp rax

[bits 16]
disk_fail:
    mov si, msg_err
    call print16
    ; 把 AH 错误码两位十六进制打到 VGA 屏幕
    mov cl, ah
    shr cl, 4
    call vga_nib
    mov cl, ah
    and cl, 0x0F
    call vga_nib
    mov si, msg_crlf
    call print16
.hang:
    hlt
    jmp .hang

; 把 CL 低 4 位以十六进制输出到 VGA（INT 10h  teletype）
vga_nib:
    push ax
    mov al, cl
    cmp al, 10
    jb .dig
    add al, 'A' - 10
    jmp .out
.dig:
    add al, '0'
.out:
    mov ah, 0x0E
    mov bh, 0
    mov bl, 0x0A
    int 0x10
    pop ax
    ret

print16:
    lodsb
    or al, al
    jz .done
    mov ah, 0x0E
    mov bh, 0
    mov bl, 0x0A
    int 0x10
    jmp print16
.done:
    ret

msg_err db 'BOOT: disk read error AH=', 0
msg_crlf db 0x0D, 0x0A, 0

; GDT：null / 64位代码(0x08) / 数据(0x10)
gdt:
    dq 0x0000000000000000
    dq 0x00AF9A000000FFFF   ; code: G=1,L=1, access 0x9A, limit 0xFFFFF
    dq 0x00CF92000000FFFF   ; data: G=1,D=1, access 0x92, limit 0xFFFFF
gdt_end:
gdt_desc:
    dw gdt_end - gdt - 1
    dd gdt

geom_spt   db 0
geom_heads db 0
bootdrv    db 0

times 510 - ($ - $$) db 0
dw 0xAA55
