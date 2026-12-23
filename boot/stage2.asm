; ============================================================
; MiniOS v0.8 — 第二阶段：从 16 位实模式一路切进 64 位长模式
; 加载地址 0x8000。做六件事：
;   1. 抓 ROM 8x8 字体放到 0x5000（内核画字用）
;   2. 切 320x200x256 图形模式（帧缓冲 0xA0000）
;   3. 搭四级页表，把前 1GB 内存按 2MB 页映射好
;   4. 开 A20、装 64 位段描述符表
;   5. 开 PAE -> 开长模式 -> 开分页
;   6. 跳进 64 位代码，控制权交给 C 内核
; 注意：切了图形模式后 BIOS 文字打印就退休了。
; ============================================================

[org 0x8000]

; ============================================================
; v1.64：尺寸全部由 build.sh 用 nasm -D 传进来，不再手抄。
; 七次「内核长高、尾部没进内存」的坑（v1.18/1.33/1.42/1.54/1.56/
; 1.62/1.64）全栽在写死的数字上——从这版起数字跟着内核走。
;   KFILE_BYTES  内核文件字节数（kernel.bin）
;   KSUM         内核文件 32 位字节和（开机体检对暗号用）
;   ZBYTES       零区/映射区字节数（v1.67 固定 0x508000：5MB BSS+栈）
;   KSLOTS       KASLR 候选坑位数（P+ZBYTES 不超 128MB）
;   BEND         __bss_end 虚拟地址（信箱 0x5814 转交内核）
;   KBASE        内核装载基址（0x9000，磁盘镜像里的落点）
;   KLINK        内核链接基址（0x4000000，虚拟门牌）
; ============================================================
%ifndef KFILE_BYTES
%error "build.sh 必须传 -DKFILE_BYTES=内核字节数"
%endif
%ifndef KSUM
%error "build.sh 必须传 -DKSUM=内核校验和"
%endif
%ifndef ZBYTES
%error "build.sh 必须传 -DZBYTES=零区字节数"
%endif
%ifndef KSLOTS
%error "build.sh 必须传 -DKSLOTS=KASLR坑位数"
%endif
%ifndef BEND
%error "build.sh 必须传 -DBEND=__bss_end"
%endif
%ifndef KBASE
%error "build.sh 必须传 -DKBASE=内核装载基址"
%endif
%ifndef KLINK
%error "build.sh 必须传 -DKLINK=内核链接基址"
%endif

[bits 16]
entry16:
    ; --- 开 A20 地址线 ---
    in al, 0x92
    or al, 2
    out 0x92, al

    cli

    ; --- 救援旗清零：热重启（救援台 rb）RAM 不清零，0x5828 残留 1 ---
    ; 会让下次开机跳过 VBE、跳错最终入口，黑屏卡死——每次开机先归零，
    ; 只有本次真的进救援（boot_rescue）才重新置 1。
    mov byte [0x5828], 0

    ; --- 抓 ROM 8x8 字体，拷到 0x5000（0x5800 < 0x7C00，安全） ---
    mov ax, 0x1130
    mov bh, 3
    int 0x10                ; ES:BP = 8x8 字体（256 字符 x 8 字节）
    push es
    pop ds                  ; DS:SI 指向字体
    mov si, bp
    xor ax, ax
    mov es, ax              ; ES:DI 指向 0x5000
    mov di, 0x5000
    mov cx, 1024            ; 2048 字节 = 1024 个字
    cld
    rep movsw
    xor ax, ax
    mov ds, ax              ; DS 回 0，后面写页表还要用

    ; ============================================================
    ; v1.64 开机账本 + 体检 + 救援入口（趁还在文字模式，BIOS 活着）
    ; ============================================================
    ; 设计（用户定稿）：第一次进不去正常系统，第二次开机自动进
    ; 修复模式。账本记在 LBA 450（v1.73 让位内核镜像挪来；v1.74 教训：内核销账必须同址）：
    ;   +0  magic 0x58475358
    ;   +4  fail_count（连续失败次数）
    ;   +8/+12  期望/实得校验和
    ;   +16  原因码（0=内核没跑完就崩，1=镜像体检不过）
    ; 内核健康走到 shell 前会把 fail_count 清零销账；销不了账
    ; （半路崩了），下次开机 stage2 看到账没销，给 10 秒倒计时
    ; （R=立刻救援 / N=硬闯正常 / 不按到点自动进修复模式）。
    mov si, msg_menu
    call s2_print
    ; --- 读账本（LBA 453 → 0x5A00，v1.89.77 从 450 挪来让位内核镜像） ---
    mov word [s2_dap_count], 1
    mov word [s2_dap_seg], 0
    mov word [s2_dap_off], 0x5A00
    mov dword [s2_dap_lba], 461
    mov dl, [0x5818]
    mov si, s2_dap
    mov ah, 0x42
    int 0x13
    jc .stat_fresh
    cmp dword [0x5A00], 0x58475358
    je .stat_have
.stat_fresh:
    mov dword [0x5A00], 0x58475358
    mov dword [0x5A04], 0
    mov dword [0x5A10], 0
.stat_have:
    mov eax, [0x5A04]         ; fail_count
    mov [0x5824], eax         ; 信箱：救援内核要看
    test eax, eax
    jz .fresh_boot
    ; --- 上次没起来：10 秒倒计时，到点自动进修复模式（第二次的约定） ---
    ; 用户定稿：R 菜单那 1 秒来不及按没关系——账没销就给足 10 秒：
    ;   按 R 立刻进救援，按 N 硬闯正常启动，什么都不按到点自动修。
    mov si, msg_autofix
    call s2_print
    mov eax, [0x5A04]
    call s2_hex32
    mov si, msg_times
    call s2_print
    mov si, msg_countdown
    call s2_print
    mov bp, 182                ; 182 x 55ms ≈ 10 秒（BP 不受 int 打扰）
.countdown:
    mov ah, 0x01
    int 0x16
    jz .cd_tick
    mov ah, 0x00
    int 0x16
    or al, 0x20
    cmp al, 'r'
    je boot_rescue
    cmp al, 'n'
    je .force_normal
    jmp .countdown             ; 其他键不算数，接着倒计时
.cd_tick:
    mov ah, 0x0E               ; 每秒点一个点，看得见在倒
    mov al, '.'
    mov bh, 0
    mov bl, 0x0A
    int 0x10
    mov ah, 0x86
    mov cx, 0x0000
    mov dx, 55000
    int 0x15
    dec bp
    jnz .countdown
    jmp boot_rescue            ; 10 秒到：自动进修复模式
.force_normal:
    jmp .menu_done             ; 硬闯：直接体检，账让内核健康后自己销
.fresh_boot:
    ; --- 1 秒内按 R → 手动进救援 ---
    ; 坑：计数器不能用 CX——下面 mov cx,0 配等待时间，而且
    ; int 15h AH=86h 返回时 CX:DX=实际耗时，把计数器一起冲了
    ; （实测 CX 变 0xFFFF，循环 65535 次 x 55ms = 卡死一小时）。
    ; 换 BP 当计数器，int 15h/16h 都不动它。
    mov bp, 18
.menu_poll:
    mov ah, 0x01
    int 0x16
    jz .menu_tick
    mov ah, 0x00
    int 0x16
    or al, 0x20
    cmp al, 'r'
    je boot_rescue
    jmp .menu_done
.menu_tick:
    mov ah, 0x86
    mov cx, 0x0000
    mov dx, 55000             ; 55ms
    int 0x15
    dec bp
    jnz .menu_poll
.menu_done:
    ; --- 体检：内核镜像逐字节求和，跟 build.sh 算的对暗号 ---
    mov esi, KBASE
    mov ecx, KFILE_BYTES
    xor eax, eax
.sum_loop:
    movzx ebx, byte [esi]
    add eax, ebx
    inc esi
    dec ecx
    jnz .sum_loop
    mov [0x5820], eax         ; 信箱：实得和
    mov dword [0x581C], KSUM  ; 信箱：期望和
    cmp eax, KSUM
    je .sum_ok
    ; --- 体检不过：报原因，记账，进救援 ---
    mov ebx, eax
    mov si, msg_badsum1
    call s2_print
    mov eax, KSUM
    call s2_hex32
    mov si, msg_badsum2
    call s2_print
    mov eax, ebx
    call s2_hex32
    mov si, msg_crlf2
    call s2_print
    ; 记账：fail_count=1，原因码 1（镜像损坏）
    mov dword [0x5A04], 1
    mov dword [0x5824], 1     ; 信箱同步：救援台 info 要显示真实失败次数
    mov eax, KSUM
    mov [0x5A08], eax
    mov eax, ebx
    mov [0x5A0C], eax
    mov dword [0x5A10], 1
    call stat_save
    jmp boot_rescue
.sum_ok:
    ; --- 体检过：记「尝试中」账（内核健康会销账） ---
    mov dword [0x5A04], 1
    mov dword [0x5A10], 0
    call stat_save

s2_mode_done:

    ; --- v1.23：VBE 高分屏（32 位色线性帧缓冲） ---
    ; v1.64：救援模式跳过这步——救援内核要的就是文字屏。
    cmp byte [0x5828], 1
    je s2_vbe_done
    ; QEMU 的模式编号跟标准 VESA 对不上（0x11B 实测是 24 位色），
    ; 干脆从 0x100 往后扫，谁是 32bpp 就用谁——这里只为点亮一块
    ; 过渡画面 + 拿到线性帧缓冲地址；真正切 1080P 是内核拧
    ; Bochs 显卡的「万能旋钮」干的。
    ; 模式信息块 256 字节放 0x4E00（页表 0x1000~0x3FFF、0x4000 留给
    ; 内核细页表、字库 0x5000，这块真空闲）。
    mov cx, 0x100
.scan:
    mov ax, 0x4F01
    mov di, 0x4E00
    int 0x10
    cmp ax, 0x004F
    jne .next
    cmp byte [0x4E00+0x19], 32      ; 信息块 +0x19 = 每像素位数
    je .found
.next:
    inc cx
    cmp cx, 0x150
    jb .scan
    jmp .fallback
.found:
    ; 设模式：bit14 = 用线性帧缓冲（不经过 0xA0000 窗口）
    mov ax, 0x4F02
    mov bx, cx
    or bx, 0x4000
    int 0x10
    cmp ax, 0x004F
    jne .fallback
    ; 抓线性帧缓冲物理地址存 0x5800（内核开机来读）
    mov eax, [0x4E00+0x28]          ; +0x28 = 帧缓冲地址
    mov [0x5800], eax
    jmp .mode_done
.fallback:
    mov ax, 0x0013                  ; 老路：320x200x256
    int 0x10
    mov dword [0x5800], 0           ; 0 = 没拿到高分屏
.mode_done:
s2_vbe_done:

    ; --- 清零页表区 0x1000 ~ 0x3FFF（PML4 / PDPT / PD 各一页） ---
    xor ax, ax
    mov di, 0x1000
    mov cx, 0x1800              ; 3 页 = 6144 个字
.zero_pt:
    mov [di], ax
    inc di
    inc di
    loop .zero_pt

    ; PML4[0] -> PDPT
    mov dword [0x1000], 0x2003
    ; PDPT[0] -> PD
    mov dword [0x2000], 0x3003

    ; PD：512 个 2MB 大页，覆盖前 1GB（present | write | PS）
    mov di, 0x3000
    mov eax, 0x83
    mov cx, 512
.fill_pd:
    mov [di], eax
    add eax, 0x200000
    add di, 8
    loop .fill_pd

    ; --- 装 64 位段描述符表 ---
    lgdt [gdt_desc]

    ; --- 开 PAE ---
    mov eax, cr4
    or eax, 1 << 5
    mov cr4, eax

    ; --- 页表基址 ---
    mov eax, 0x1000
    mov cr3, eax

    ; --- 开长模式（EFER.LME） ---
    mov ecx, 0xC0000080
    rdmsr
    or eax, 1 << 8
    wrmsr

    ; --- 开保护模式 + 分页，跳进 32 位过渡 ---
    mov eax, cr0
    or eax, (1 << 31) | (1 << 0)
    mov cr0, eax

    jmp 0x08:entry32              ; 0x08 = 32 位过渡代码段

[bits 32]
entry32:
    mov eax, 0x10                 ; 0x10 = 数据段
    mov ds, eax
    mov ss, eax
    mov esp, 0x7C00

    ; ============================================================
    ; v1.61 KASLR：给内核换随机住址，门牌（虚拟 0x8200）不变
    ; ============================================================
    ; 候选坑位：P ∈ [0x4000000, 0x7AF8000]，4KB 对齐，共 14335 个。
    ;   下限 64MB：避开用户区（2-54MB）、子页表/影子（54-55MB）、
    ;         副本区（55-59MB）、内核堆（62-64MB）；
    ;   上限：P+0x508000 ≤ 0x8000000（QEMU -m 128M 的内存顶）。
    ; 内核内存映像（含 BSS）链接在 0x4000000，最长 5MB+32KB——
    ; 三张细页表（PD[32..34]）映射虚拟 0x4000000~0x4508000。
    ; 内核内存映像（含 BSS）实际到 0x8ED60（readelf：.bss vaddr
    ; 0x32300 size 0x5CA60，v1.62 内核长到 172228 字节），细页表
    ; 必须映射虚拟 0x8000~0x8EFFF 整整 0x87000 字节——第一版只
    ; 映射到 0x39000，BSS 高位走恒等映射，内核清 BSS 时把 P 区
    ; 镜像砸了，取指取到零字节直接三重故障（崩溃点 IP=0x840c，
    ; scroll_up 内）。
    ; 熵源：rdtsc ⊕ PIT 通道 0 计数（全速模式下每次开机都不同；
    ; icount 单步模式下 rdtsc 是确定的，那是调试模式的取舍）。
    ; 信箱 0x5810 存 4KB 对齐的拷贝基址 P——页表项低 12 位是标志
    ; 位，物理地址必须页对齐。第一版拿 P-0x200 当基址，CPU 把
    ; 0x64203 读成物理 0x64000，跟拷贝落点差 0x200，取指落空
    ; （实测三重故障，493 连跪）。
    rdtsc
    xor eax, edx                  ; 高低位互相搅一遍
    xor al, al
    out 0x43, al                  ; 锁存 PIT 通道 0 计数
    in al, 0x40
    xor ah, al                    ; 时钟抖动混进熵值
    mov ecx, KSLOTS               ; 坑位数随内核内存映像算，不再手抄
    xor edx, edx
    div ecx                       ; edx = 0..KSLOTS-1，坑位号
    shl edx, 12
    add edx, 0x4000000            ; edx = P（4KB 对齐拷贝基址，64MB 起）

    ; --- 先清零整个目标区 [P, P+ZBYTES) ---
    ; 文件内容只有 [0x8000,KBASE+KFILE_BYTES)，BSS（到 BEND）不在
    ; 文件里。v1.60 靠 QEMU 冷启动零页才"碰巧"是零，直接拷贝会把
    ; 上次开机的残留一起带过去——先整片清零，BSS 天然为零。
    ; v1.64：ZBYTES 覆盖到 __bss_end 取页对齐，BSS 高位不再裸奔。
    mov edi, edx
    mov ecx, ZBYTES/4             ; ZBYTES / 4 个双字
    xor eax, eax
    cld
    rep stosd

    ; --- 搬家：[0x8000, KBASE+KFILE_BYTES) -> [P,...) ---
    ; 文件内容只有 [0x8000,KBASE+KFILE_BYTES)，BSS（到 BEND）不在
    ; 文件里，上面已整片清零。v1.67：stage2 自己不再跟车——内核
    ; 搬到 0x4000000 后 stage2 继续在低 2MB 恒等映射里跑，跳
    ; KLINK 才落得了地。
    ; v1.64.1：stage2 垫到 4KB，内核基址 KBASE=0x9000，拷贝范围
    ; 跟着门牌走，不再写死。
    mov ebx, edx                  ; ebx = P，填页表时还要用
    mov esi, 0x8000
    mov edi, edx
    mov ecx, (KBASE-0x8000+KFILE_BYTES+3)/4   ; stage2 垫区 + 内核文件
    cld
    rep movsd
    mov [0x5810], ebx             ; 信箱：把 P 交给内核（0x5810，dword）
    mov dword [0x5814], BEND      ; 信箱：内核内存映像尾（kpti 用）
    mov dword [0x582C], KFILE_BYTES  ; 信箱：内核文件字节数（救援内核 info 现场重算用）

    ; --- 填内核区三张细页表（PD[32..34]）：虚拟 [KLINK, KLINK+ZBYTES)
    ; -> [P, P+ZBYTES)，区间外不映射（摸到就 #PF，比恒等映射到
    ; 不存在的 RAM 干净）。v1.71：内核链接基址挪到 0x4000000（64MB），
    ; BSS 红线 5MB。v1.73：三张 PT 放 0x3D000/
    ; 0x3E000/0x3F000（装载镜像 0x3D000 之上的空闲 RAM，build.sh
    ; 的 KEND 关卡保证镜像永不越界）。v1.89.36：内核再长高，PT 区
    ; 挪到 0x3E000/0x3F000/0x40000（装载上限 0x3E000，build.sh 关卡
    ; 同步；0x40000 以上空闲）。v1.89.58：内核再长（每核 TSS+AP 专用
    ; IST1 栈），PT 区挪到 0x42000/0x43000/0x44000（装载上限 0x3F800，
    ; boot.asm 补第十二段 LBA 433~439，封印 440 不动）。低 2MB 保持
    ; 大页恒等——stage2
    ; 自己（0x8000）、信箱、字体、AP 蹦床都在这，不用搬家续命。
    ; vm.c 之后只做上锁，不再重建这三张表。
    ; 长模式 PTE 是 8 字节！第一版只写 4 字节还每次 +4，512 个
    ; dword 连续铺满整页——每个 PTE 的高 32 位被下一项的值占住，
    ; 保留位置位，mov cr3 后第一条取指就 #PF e=0x8（保留位），
    ; 三重故障重启循环。低 32 位写值、高 32 位必须补 0。
%macro FILL_KPT 2
    mov edi, %1
    xor ecx, ecx
%%fill_pt:
    mov eax, ecx
    shl eax, 12                   ; 页内偏移
    add eax, %2                   ; + 本 PT 管的 2MB 基址 = 虚拟地址
    cmp eax, KLINK
    jb %%absent
    cmp eax, KLINK+ZBYTES
    jae %%absent
    add eax, ebx                  ; + P
    sub eax, KLINK                ; - 内核虚拟基址
    add eax, 0x1000               ; + 内核文件在拷贝区的偏移（源 0x8000 起、
                                  ;   内核在 0x9000，v1.67.1 补回这一页：
                                  ;   旧公式让入口落空，取指取到垫区垃圾）
    or eax, 0x003                 ; PTE 低位：Present + RW（v1.67 补课：
                                  ; 裸地址 P=0，跳过去第一条取指就 #PF）
    jmp %%write
%%absent:
    xor eax, eax
%%write:
    mov [edi], eax
    mov dword [edi+4], 0
    add edi, 8
    inc ecx
    cmp ecx, 512
    jb %%fill_pt
%endmacro
    FILL_KPT 0x42000, 0x4000000   ; PD[32]：内核 0x4000000~0x4200000
    FILL_KPT 0x43000, 0x4200000   ; PD[33]：内核 0x4200000~0x4400000
    FILL_KPT 0x44000, 0x4400000   ; PD[34]：内核 0x4400000~0x4600000

    ; --- 页目录 32/33/34 号挂细页表，刷 CR3 ---
    mov dword [0x3000+32*8], 0x42003
    mov dword [0x3000+33*8], 0x43003
    mov dword [0x3000+34*8], 0x44003
    mov eax, 0x1000
    mov cr3, eax                  ; 刷 TLB：从这条指令起走新地图

    ; --- 正式跳进 64 位 ---
    jmp 0x18:entry64              ; 0x18 = 64 位代码段（L=1）

[bits 64]
entry64:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov rsp, 0x7C00

    ; --- v1.64：救援旗立着 → 跳 64 位救援内核（0x6000 恒等映射） ---
    cmp byte [0x5828], 1
    je .rescue

    ; --- 控制权交给 C 内核（链接在 KLINK=0x4000000） ---
    jmp KLINK
.rescue:
    jmp 0x6000

; ------------------------------------------------------------
; 64 位段描述符表
; ------------------------------------------------------------
align 8
gdt64:
    dq 0x0000000000000000       ; 空
    dq 0x00CF9A000000FFFF       ; 32 位过渡代码段（D=1, L=0）
    dq 0x00CF92000000FFFF       ; 数据段
    dq 0x00AF9A000000FFFF       ; 64 位代码段（L=1, D=0）
gdt_end:

gdt_desc:
    dw gdt_end - gdt64 - 1
    dd gdt64

; ============================================================
; v1.64：进救援内核——从 LBA 100000 读到 0x6000，然后照常切
; 长模式（页表对 0x6000 是恒等映射），最后跳 0x6000。
; 救援内核是独立的 64 位程序，不依赖主内核：自己点 VGA 文字屏、
; 自己驱动 ATA 盘。主内核体检不过、用户按 R、或账本没销时落到这。
; 注意：这里还是 16 位实模式（长模式在后面才切），别被文件位置骗了。
; ============================================================
[bits 16]
boot_rescue:
    mov byte [0x5828], 1         ; 救援旗：VBE 与最终跳转都看它
    mov si, msg_rescue
    call s2_print
    ; 读救援内核：RSECT 扇区到 0x6000（build.sh 按实际大小传）
    mov word [s2_dap_count], RSECT
    mov word [s2_dap_seg], 0x0000
    mov word [s2_dap_off], 0x6000
    mov dword [s2_dap_lba], 100000
    mov dl, [0x5818]
    mov si, s2_dap
    mov ah, 0x42
    int 0x13
    jnc .go
    mov si, msg_norescue
    call s2_print
.hang:
    hlt
    jmp .hang
.go:
    jmp s2_vbe_done              ; 回主路：跳过 VBE，切长模式

; ---- v1.64：把账本（0x5A00 的 512 字节）写回 LBA 453（v1.89.77 从 450 挪来）----
stat_save:
    mov word [s2_dap_count], 1
    mov word [s2_dap_seg], 0x0000
    mov word [s2_dap_off], 0x5A00
    mov dword [s2_dap_lba], 461
    mov dl, [0x5818]
    mov si, s2_dap
    mov ah, 0x43                 ; 扩展写
    int 0x13
    ret

; ---- v1.64：stage2 自己的打印（16 位文字口） ----
[bits 16]
s2_print:
    lodsb
    or al, al
    jz .done
    mov ah, 0x0E
    mov bh, 0
    mov bl, 0x0A
    int 0x10
    jmp s2_print
.done:
    ret

s2_hex32:
    mov ecx, 8
.h32:
    rol eax, 4
    push eax
    and al, 0x0F
    cmp al, 10
    jb .dig
    add al, 'A'-10
    jmp .emit
.dig:
    add al, '0'
.emit:
    mov ah, 0x0E
    mov bh, 0
    mov bl, 0x0A
    int 0x10
    pop eax
    loop .h32
    ret

; ---- v1.64：stage2 的磁盘地址包（读救援内核用） ----
align 8
s2_dap:
    dw 16                  ; 地址包大小
s2_dap_count: dw 0         ; 扇区数
s2_dap_off:   dw 0         ; 偏移
s2_dap_seg:   dw 0         ; 段
s2_dap_lba:   dq 0         ; 起始 LBA

msg_menu     db 'R=rescue  checking kernel...', 0x0D, 0x0A, 0
msg_autofix  db 'LAST BOOT FAILED (', 0
msg_times    db ' times) - repair mode in 10s...', 0x0D, 0x0A, 0
msg_countdown db 'R=rescue now, N=boot normal anyway:', 0
msg_badsum1  db 'XHG OS: KERNEL IMAGE BROKEN! expect=', 0
msg_badsum2  db ' got=', 0
msg_crlf2    db 0x0D, 0x0A, 'kernel tail not loaded? entering rescue...', 0x0D, 0x0A, 0
msg_rescue   db 'loading rescue kernel (64-bit)...', 0x0D, 0x0A, 0
msg_norescue db 'RESCUE KERNEL NOT FOUND at LBA 100000!', 0
