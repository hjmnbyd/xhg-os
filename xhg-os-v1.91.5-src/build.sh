#!/bin/sh
# MiniOS 一键构建脚本（沙箱与 R61/antiX 通用）
# 用法：./build.sh
# 产物：boot/floppy.img（64MB 磁盘镜像，含引导+内核+演示程序）
set -e
cd "$(dirname "$0")"
# 兼容两种布局：脚本在源码目录内，或脚本与 os/ 目录同级（部署包布局）
if [ ! -f boot/boot.asm ] && [ -f os/boot/boot.asm ]; then
    cd os
fi

echo "[1/6] 引导扇区..."
nasm -f bin boot/boot.asm   -o boot/boot.bin

echo "[2/6] 内核汇编部分..."
nasm -f bin kernel/smp_ap.asm -o kernel/smp_ap.bin
nasm -f elf64 kernel/isr.asm          -o kernel/isr.o
nasm -f elf64 kernel/kernel_entry.asm -o kernel/kernel_entry.o
nasm -f elf64 kernel/user.asm         -o kernel/user.o

echo "[3/6] 内核 C 部分..."
# v1.89.5：-ffunction-sections -fdata-sections + 链接 --gc-sections——
# 内核顶到 0x3D000 装载硬能力（v1.89.4 只剩几百字节余量），按函数
# 拆节让链接器丢掉没人引用的死代码，实测省约 4KB，给后续版本留余量。
# v1.89.7：-Os 改 -Oz（GCC13 更激进压体积）——arena 修复代码顶爆 0x3D000
# 硬能力（0x3D2D8），-Oz 降到 209624B，尾 0x3C238，余量 3560B。
CFLAGS="-m64 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -fno-builtin -nostdlib -Oz -Wall -mno-mmx -mno-sse -mno-sse2 -mno-sse3 -mno-red-zone -ffunction-sections -fdata-sections"
for f in kernel/*.c; do
    gcc $CFLAGS -c "$f" -o "${f%.c}.o"
done

echo "[4/6] 链接内核..."
ld -T kernel/link.ld --gc-sections -o kernel/kernel.elf kernel/*.o
objcopy -O binary kernel/kernel.elf kernel/kernel.bin
KBYTES=$(wc -c < kernel/kernel.bin)
KSUM=$(python3 -c "print(sum(open('kernel/kernel.bin','rb').read()) & 0xFFFFFFFF)")
BEND=$(nm kernel/kernel.elf | awk '$3=="__bss_end" { print $1 }')
BEND=$(( 0x$BEND ))
# v1.71：内核链接基址挪到 0x4000000（64MB），BSS 红线 5MB。
# 映射/清零区固定 0x508000（5MB BSS + 32KB 栈顶余量）；KASLR 窗口
# 挪到 64~128MB（QEMU -m 128M），避开用户区 2-54MB、子页表/副本区
# 54-59MB、内核堆 62-64MB。16~32MB 的旧窗口退役。
KLINK=0x4000000
ZBYTES=$(( 0x508000 ))
# v1.67.1：内核文件在拷贝区头部偏移 0x1000（源 0x8000 起，内核在 0x9000），
# 映射整体上移一页；KSLOTS 相应扣掉 0x1000，保证 P_max+0x1000+ZBYTES
# 不越过 128MB 内存顶。
# v1.89.72（r18971a 判读定案）：KASLR 窗口从「到 128MB 顶」收窄到
# exec arena 底 0x4600000 为止——v1.89.7 arena 设计时假定内核顶
# 固定 0x4600000（「内核顶 0x4600000 之上」），但 v1.61 KASLR 把坑位
# 随机到 0x7AF8000，两窗口重叠（坑位 >0x4600000 的开机约占 86%）：
# arena 根表/cpt/栈副本/26MB scratch 全落在内核镜像物理页上——
# glxtest exec 清零 scratch 把内核 .text 物理页整页写零（r18971a r1
# 验尸金丝雀 0/0|0/0|b2 实锤），exec 子内存吃进内核镜像字节
# （r2/r4/r5 确定性野指针 cr2=bb89eb79e7eed236=内核镜像字节）。
# 崩/冻/风暴三案同源。窗口收窄后 P_max+0x1000+ZBYTES ≤ 0x4600000，
# 内核物理镜像与 arena 永不相交（248 个坑位，熵 7.97 bit）。
KSLOTS=$(( (0x4600000 - KLINK - ZBYTES - 0x1000) / 4096 + 1 ))
echo "    kernel.bin: $KBYTES 字节  sum=$KSUM  __bss_end=$BEND"

# ---- v1.64 三道关卡：内核长高以前是静默炸机，现在当场报原因 ----
# v1.64.1：stage2 长到 1219 字节（账本+体检+救援），还按老规矩占 512 字节
#   的话，truncate -s 1024 会把 stage2 尾巴砍掉、内核顶进 0x8200——
#   stage2 执行到 EFER.LME 那条指令正好越过 512 字节边界，后面全是
#   内核字节当代码跑，直接跑飞。现在 stage2 垫到 4.5KB（LBA 1~8），
#   内核从 LBA 9 起——装载地址 = 0x8000+(LBA-1)*512，LBA 9 正好 0x9000。
KBASE=0x9000
KEND=$(( KBASE + KBYTES ))
# v1.74：内核长高（fbdev 图形子系统），装载软上限从 0x39400 提到
# 0x3B000。硬能力 0x3D000 不动（v1.73 段表已铺到 0x3CFFF）；内核
# 201444B=394 扇区，尾 LBA 402 < 封印 440，账本 450、app3 460 无虞。
# v1.78：内核长到 205560B（UDP socket 接线），软上限提到 0x3C000——
# 仍在段表 0x3CFFF 和硬能力 0x3D000 之内；尾 LBA 411 < 封印 440。
# v1.81：内核长到 209656B（PIE 装载 + ffstore 兜底 + ata3 多扇区），
# 软上限提到 0x3D000（boot.asm v1.73 起装载能力即 0x3D000，页表区
# 挪到 0x3D000 之后）；尾 LBA 419 < 封印 440，账本 450、app3 460 无虞。
# v1.89.36：内核长到 213720B（AP 装内核 GDT+TSS + [ts] 审计修正），
# 装载硬能力提到 0x3E000——boot.asm 补第十一装载段（LBA 425~432 →
# 0x3D000~0x3DFFF），页表区挪到 0x3E000~0x41000（stage2/proc.c/kpti.c
# 四处同步）；0x3E000 满载时尾 LBA 433 仍 < 封印 440。
# v1.89.58：内核长到 217848B（每核 TSS + AP 专用 IST1 栈，r18957a r5
# 崩轮实锤 TR=0 上 #DF 挂 IST 送达即 #GP），装载硬能力提到 0x3F800——
# boot.asm 补第十二装载段（LBA 433~439 → 0x3E000~0x3F7FF），页表区挪到
# 0x41000~0x43FFF（stage2/proc.c×2/kpti.c 五处同步）；封印 440、账本
# 450、app3 460 均不动；0x3F800 满载时尾 LBA 439 仍 < 封印 440。
# v1.89.75：内核长到 221944B（四件套鉴别探针），踩出两颗地雷——
# ①第十二段实写 7 扇区只盖到 0x3EDFF（v1.89.58 注释 0x3F7FF 是
#   12 扇区的账），内核尾 0x538B 没进内存→开机崩循环串口零输出，
#   boot.asm 补满 12 扇区（LBA 433~444 → 0x3E000~0x3F7FF）；
# ②内核尾 LBA 442 > 封印 440，封印 dd 反把内核尾 3 扇区盖掉——
#   封印挪 LBA 444（kernel/xhg.c XHG_SEAL_LBA 同步），硬能力收到
#   0x3F600（LBA 443 止，账本 450、app3 460 不动）。
# v1.91（0 点任务单）：内核长到 230168B（SMEP/SMAP+探针），boot.asm 补第十
#   四装载段（LBA 452~459 → 0x40600~0x415FF），PT 区挪 0x42000/0x43000/
#   0x44000（stage2/proc.c/kpti.c 同步），封印/账本挪 460/461（xhg.c/
#   stage2.asm 同步），app3 480 不动；硬能力提到 0x41600。
if [ "$KEND" -gt $(( 0x41600 )) ]; then
    echo "错误：内核文件尾 0x$(printf %x $KEND) 超过引导装载硬能力（0x41600，"
    echo "      封印在 LBA 460）。给 boot.asm 补装载段+挪封印或瘦身！"
    exit 1
fi
if [ "$BEND" -gt $(( 0x4500000 )) ]; then
    echo "错误：__bss_end=$BEND 超过 5MB 红线（0x4500000，内核区到 0x4600000，"
    echo "      栈顶 0x4504000）。给 BSS 瘦身或把 KLINK/红线再往上挪！"
    exit 1
fi

echo "[5/6] 救援内核（64 位独立）..."
nasm -f elf64 boot/rescue_entry.asm -o boot/rescue_entry.o
gcc $CFLAGS -c boot/rescue.c -o boot/rescue.o
ld -T boot/rescue.ld -o boot/rescue.elf boot/rescue_entry.o boot/rescue.o
objcopy -O binary boot/rescue.elf boot/rescue.bin
RBYTES=$(wc -c < boot/rescue.bin)
RSECT=$(( (RBYTES + 511) / 512 ))
if [ "$RSECT" -gt 12 ]; then
    echo "错误：救援内核 $RBYTES 字节超过 6KB（12 扇区）——0x6000 装载区"
    echo "      顶到 0x7800 的栈区了。给 rescue 瘦身！"
    exit 1
fi
echo "    rescue.bin: $RBYTES 字节（$RSECT 扇区）"

echo "[6/6] 第二阶段（尺寸全部由 -D 传入，不再手抄）..."
nasm -f bin boot/stage2.asm -o boot/stage2.bin \
     -DKFILE_BYTES=$KBYTES -DKSUM=$KSUM \
     -DZBYTES=$ZBYTES -DKSLOTS=$KSLOTS -DBEND=$BEND -DRSECT=$RSECT \
     -DKBASE=$KBASE -DKLINK=$KLINK

echo "[组装] 磁盘镜像..."
cat boot/boot.bin boot/stage2.bin > boot/floppy.img
# v1.64.1：垫到 4608 字节（9 扇区）——stage2 有 1219 字节了，还垫 1024
# 会把它砍断；内核要从 LBA 9 起才落在内存 0x9000（装载=0x8000+(LBA-1)*512）
truncate -s 4608 boot/floppy.img
cat kernel/kernel.bin >> boot/floppy.img
# 磁盘扩到 64MB（用户定的标准配置）
truncate -s 64M boot/floppy.img

# v1.64：救援内核 → LBA 100000（64MB 盘的空旷区，MFS/演示程序都碰不到）
dd if=boot/rescue.bin of=boot/floppy.img bs=512 seek=100000 conv=notrunc status=none
echo "    rescue.bin → 扇区 100000"

# 演示程序（如有）：写进镜像 32 号扇区，run 命令加载执行
if [ -f app/app.asm ] || [ -f app/app.c ]; then
    if [ -f app/app.c ]; then
        gcc $CFLAGS -c app/app.c -o app/app.o
        ld -T app/app.ld -o app/app.elf app/app.o
        objcopy -O binary app/app.elf app/app.bin
    fi
    dd if=app/app.bin of=boot/floppy.img bs=512 seek=600 conv=notrunc status=none
    echo "    app.bin: $(wc -c < app/app.bin) 字节 → 扇区 300"
fi

# v1.1：ELF 用户程序（ring 3）→ 64 号扇区，run3 命令加载
if [ -f app/app3.c ]; then
    gcc $CFLAGS -c app/app3.c -o app/app3.o
    ld -T app/app3.ld -o app/app3.elf app/app3.o
    dd if=app/app3.elf of=boot/floppy.img bs=512 seek=480 conv=notrunc status=none
    echo "    app3.elf: $(wc -c < app/app3.elf) 字节 → 扇区 460"
fi

# v1.12：真正的 Linux 静态 ELF → 500 号扇区，linux 命令加载（兼容层跑）
if [ -f app/hello_linux.asm ]; then
    nasm -f elf64 app/hello_linux.asm -o app/hello_linux.o
    ld -m elf_x86_64 -static -e _start -Ttext=0x201000 \
       app/hello_linux.o -o app/hello_linux
    dd if=app/hello_linux of=boot/floppy.img bs=512 seek=500 conv=notrunc status=none
    echo "    hello_linux: $(wc -c < app/hello_linux) 字节 → 扇区 500"
fi

# v1.13：glibc 静态 C 程序 → 2000 号扇区，linux2 命令加载（流式装载）
if [ -f app/glibc_hello.c ]; then
    gcc -static -O2 app/glibc_hello.c -o app/glibc_hello
    dd if=app/glibc_hello of=boot/floppy.img bs=512 seek=2000 conv=notrunc status=none
    echo "    glibc_hello: $(wc -c < app/glibc_hello) 字节 → 扇区 2000"
fi

# v1.17：glibc 交互程序 → 6000 号扇区，linux3 命令加载
# （注意：glibc_hello 有 1535 扇区，占 LBA 2000~3535，写在 3000 会踩掉它的尾巴）
if [ -f app/glibc_hello2.c ]; then
    gcc -static -O2 app/glibc_hello2.c -o app/glibc_hello2
    dd if=app/glibc_hello2 of=boot/floppy.img bs=512 seek=6000 conv=notrunc status=none
    echo "    glibc_hello2: $(wc -c < app/glibc_hello2) 字节 → 扇区 6000"
fi

# v1.18：glibc 进程家族演示 → 8000 号扇区，linux4 命令加载
# （fork/exec/wait/kill；glibc_hello2 有 1543 扇区占 6000~7543，
#   写 7000 会踩掉它的尾巴——v1.17 的扇区重叠坑原样复刻过一次）
if [ -f app/glibc_fork.c ]; then
    gcc -static -O2 app/glibc_fork.c -o app/glibc_fork
    dd if=app/glibc_fork of=boot/floppy.img bs=512 seek=16896 conv=notrunc status=none
    echo "    glibc_fork: $(wc -c < app/glibc_fork) 字节 → 扇区 16896"
fi

# v1.19：glibc 文件系统演示 → 19000 号扇区，linux5 命令加载
# （MFS 占 LBA 8192~16394，glibc_fork 占 16896~18440，19000 起干净）
if [ -f app/glibc_vfs.c ]; then
    gcc -static -O2 app/glibc_vfs.c -o app/glibc_vfs
    dd if=app/glibc_vfs of=boot/floppy.img bs=512 seek=19000 conv=notrunc status=none
    echo "    glibc_vfs: $(wc -c < app/glibc_vfs) 字节 → 扇区 19000"
fi

# v1.20：动态链接 glibc 程序 → 21000 号扇区，linux6 命令加载
# （不加 -static！程序里只有 GOT 空位，链接工作交给 ld.so）
if [ -f app/glibc_dyn.c ]; then
    gcc -no-pie -O2 app/glibc_dyn.c -o app/glibc_dyn
    dd if=app/glibc_dyn of=boot/floppy.img bs=512 seek=21000 conv=notrunc status=none
    echo "    glibc_dyn: $(wc -c < app/glibc_dyn) 字节 → 扇区 21000"
fi

# v1.20：动态链接器 + 动态库 → 30000 / 31000 号扇区
# （ld.so 约 230KB、libc.so.6 约 2.1MB，都远超 MFS 单文件上限，
#   整块放裸扇区，内核 vfs.c 的登记表按路径认领。扇区号与
#   kernel.h 的 RAW_LD_LBA / RAW_LIBC_LBA 一一对应。）
LD_SO=$(readlink -f /lib64/ld-linux-x86-64.so.2 2>/dev/null || echo /lib/x86_64-linux-gnu/ld-linux-x86-64.so.2)
LIBC_SO=/lib/x86_64-linux-gnu/libc.so.6
if [ -f "$LD_SO" ] && [ -f "$LIBC_SO" ]; then
    dd if="$LD_SO" of=boot/floppy.img bs=512 seek=30000 conv=notrunc status=none
    dd if="$LIBC_SO" of=boot/floppy.img bs=512 seek=31000 conv=notrunc status=none
    echo "    ld-linux: $(wc -c < "$LD_SO") 字节 → 扇区 30000"
    echo "    libc.so.6: $(wc -c < "$LIBC_SO") 字节 → 扇区 31000"
else
    echo "    [警告] 找不到动态链接器/动态库，linux6 将不可用"
fi

# v1.21：glibc 网络演示 → 36000 号扇区，linux7 命令加载
# （libc.so.6 约 4161 扇区占 31000~35161，36000 起干净）
if [ -f app/glibc_net.c ]; then
    gcc -static -O2 app/glibc_net.c -o app/glibc_net
    dd if=app/glibc_net of=boot/floppy.img bs=512 seek=36000 conv=notrunc status=none
    echo "    glibc_net: $(wc -c < app/glibc_net) 字节 → 扇区 39000"
fi

# v1.22：glibc 管道演示 → 38000 号扇区，linux8 命令加载
# （网络程序约 1537 扇区占 36000~37537，38000 起干净）
if [ -f app/glibc_pipe.c ]; then
    gcc -static -O2 app/glibc_pipe.c -o app/glibc_pipe
    dd if=app/glibc_pipe of=boot/floppy.img bs=512 seek=38000 conv=notrunc status=none
    echo "    glibc_pipe: $(wc -c < app/glibc_pipe) 字节 → 扇区 38000"
fi

# v1.25：Alpine busybox（静态 musl）→ 55000 号扇区，busybox/linux9 命令加载
# （安装槽 42000+8*1600=54800 之后；约 2004 扇区占 55000~57004）
if [ -f app/busybox.static ]; then
    dd if=app/busybox.static of=boot/floppy.img bs=512 seek=55000 conv=notrunc status=none
    echo "    busybox.static: $(wc -c < app/busybox.static) 字节 → 扇区 55000"
else
    echo "    [警告] 缺 app/busybox.static，busybox 命令将不可用"
fi

# v1.25：glibc 文件操作演示 → 58000 号扇区，linux10 命令加载
# （busybox 尾约 57004，58000 起干净）
if [ -f app/glibc_fs.c ]; then
    gcc -static -O2 app/glibc_fs.c -o app/glibc_fs
    dd if=app/glibc_fs of=boot/floppy.img bs=512 seek=58000 conv=notrunc status=none
    echo "    glibc_fs: $(wc -c < app/glibc_fs) 字节 → 扇区 58000"
fi

# v1.29：glibc 环境变量演示 → 60000 号扇区，linux11 命令加载
# （glibc_fs 约 1543 扇区，尾约 59543，60000 起干净）
if [ -f app/glibc_env.c ]; then
    gcc -static -O2 app/glibc_env.c -o app/glibc_env
    dd if=app/glibc_env of=boot/floppy.img bs=512 seek=60000 conv=notrunc status=none
    echo "    glibc_env: $(wc -c < app/glibc_env) 字节 → 扇区 60000"
fi

# v1.30：glibc 信号演示 → 62000 号扇区，linux12 命令加载
# （glibc_env 尾约 61543，62000 起干净）
if [ -f app/glibc_sig.c ]; then
    gcc -static -O2 app/glibc_sig.c -o app/glibc_sig
    dd if=app/glibc_sig of=boot/floppy.img bs=512 seek=62000 conv=notrunc status=none
    echo "    glibc_sig: $(wc -c < app/glibc_sig) 字节 → 扇区 62000"
fi

# v1.31：glibc 终端模式演示 → 64000 号扇区
# （glibc_sig 尾约 62500，64000 起干净）
if [ -f app/glibc_termios.c ]; then
    gcc -static -O2 app/glibc_termios.c -o app/glibc_termios
    dd if=app/glibc_termios of=boot/floppy.img bs=512 seek=64000 conv=notrunc status=none
    echo "    glibc_termios: $(wc -c < app/glibc_termios) 字节 → 扇区 64000"
fi

# v1.32：dlopen 插件 → 66000 号扇区（rawtab 登记 /plugin.so）
# （glibc_termios 约 1550 扇区，尾约 65550，66000 起干净）
if [ -f app/plugin.c ]; then
    gcc -fPIC -shared -O2 app/plugin.c -o app/plugin.so
    dd if=app/plugin.so of=boot/floppy.img bs=512 seek=66000 conv=notrunc status=none
    echo "    plugin.so: $(wc -c < app/plugin.so) 字节 → 扇区 66000"
fi

# v1.32：dlopen 演示（动态链接，走 ld.so）→ 68000 号扇区，linux14 命令加载
# （plugin.so 很小 <20 扇区，68000 起干净。不加 -static，dlopen 在 ld.so 里）
if [ -f app/glibc_dlopen.c ]; then
    gcc -no-pie -O2 app/glibc_dlopen.c -o app/glibc_dlopen
    dd if=app/glibc_dlopen of=boot/floppy.img bs=512 seek=68000 conv=notrunc status=none
    echo "    glibc_dlopen: $(wc -c < app/glibc_dlopen) 字节 → 扇区 68000"
fi

# v1.34：W^X 验收程序 → 70000 号扇区，wxtest 命令加载
# （glibc_dlopen 约 1540 扇区，尾约 69540，70000 起干净）
if [ -f app/wx_test.c ]; then
    gcc -static -O2 app/wx_test.c -o app/wx_test
    dd if=app/wx_test of=boot/floppy.img bs=512 seek=70000 conv=notrunc status=none
    echo "    wx_test: $(wc -c < app/wx_test) 字节 → 扇区 70000"
fi

# v1.34：回归辅助 mksample → 72000 号扇区（install 72000 mksample 后运行，
# 造 /d1/xhg.txt 给 xhgsum 算指纹；wx_test 约 1540 扇区，尾约 71540，72000 起干净）
if [ -f app/mksample.c ]; then
    gcc -static -O2 app/mksample.c -o app/mksample
    dd if=app/mksample of=boot/floppy.img bs=512 seek=72000 conv=notrunc status=none
    echo "    mksample: $(wc -c < app/mksample) 字节 → 扇区 72000"
fi

# v1.34：XHG 内核指纹封印 → LBA 360（v1.45 内核长过 178176 字节，
# 350 落进内核镜像自身必 TAMPER——挪到 360，仍在 app3（400）之前）（开机 POST 第 11 项对暗号用）。
# v1.35.1 起内核只读区涨过 137216 字节，原 LBA 270 落进内核镜像自身和
# 引导第五段装载范围（LBA 1-320），封印覆盖内核尾部必 TAMPER 误报——
# 挪到 350：装载区外、app3（400）之前。只算只读区（.text+.rodata，
# 0x9000 起 __ro_end 止）——.data 开机后会变，封它必冤枉。
# 封印工具与内核共用 kernel/xhg.h 一份实现。
if [ -f tools/xhgseal.c ]; then
    gcc -O2 -o tools/xhgseal tools/xhgseal.c
    RO_END=$(nm kernel/kernel.elf | awk '$3=="__ro_end" { print "0x" $1 }')
    # v1.67：VMA/LMA 分离后，文件偏移 = RO_END(VMA) - KLINK(VMA)
    RO_OFF=$(( RO_END - KLINK ))
    tools/xhgseal kernel/kernel.bin "$RO_OFF" boot/xhgseal.bin
    dd if=boot/xhgseal.bin of=boot/floppy.img bs=512 seek=460 conv=notrunc status=none
    echo "    XHG seal: ro_end_off=$RO_OFF → 扇区 444（v1.89.75 从 440 挪来）"
fi

# v1.67：pthread 验收 → 82000 号扇区，linuxpt 命令加载
# （ai 在 81000，壁纸 90000 起，82000/84000 起干净）
if [ -f app/glibc_pt.c ]; then
    gcc -static -O2 app/glibc_pt.c -o app/glibc_pt
    dd if=app/glibc_pt of=boot/floppy.img bs=512 seek=82000 conv=notrunc status=none
    echo "    glibc_pt: $(wc -c < app/glibc_pt) 字节 → 扇区 82000"
fi

# v1.67：epoll 验收 → 84000 号扇区，linuxep 命令加载
if [ -f app/glibc_ep.c ]; then
    gcc -static -O2 app/glibc_ep.c -o app/glibc_ep
    dd if=app/glibc_ep of=boot/floppy.img bs=512 seek=84000 conv=notrunc status=none
    echo "    glibc_ep: $(wc -c < app/glibc_ep) 字节 → 扇区 84000"
fi

# v1.68：echo 服务器验收 → 86000 号扇区，linuxserv 命令加载
# （ep 尾约 85535，serv 86000 起；poll 88000 起；壁纸 90000~100130；
#   evt 101000 起、tfd 诊断 103000 起——壁纸区后干净）
if [ -f app/glibc_serv.c ]; then
    gcc -static -O2 app/glibc_serv.c -o app/glibc_serv
    dd if=app/glibc_serv of=boot/floppy.img bs=512 seek=86000 conv=notrunc status=none
    echo "    glibc_serv: $(wc -c < app/glibc_serv) 字节 → 扇区 86000"
fi

# v1.68：poll/select 验收 → 88000 号扇区，linuxpoll 命令加载
if [ -f app/glibc_poll.c ]; then
    gcc -static -O2 app/glibc_poll.c -o app/glibc_poll
    dd if=app/glibc_poll of=boot/floppy.img bs=512 seek=88000 conv=notrunc status=none
    echo "    glibc_poll: $(wc -c < app/glibc_poll) 字节 → 扇区 88000"
fi

# v1.68：eventfd/timerfd 验收 → 101000 号扇区，linuxevt 命令加载
# （v1.68 初版误烧 89000，与 poll 尾 89535 重叠、踩壁纸 wp1 头，
#   linuxpoll 因此崩机——挪到壁纸区后）
if [ -f app/glibc_evt.c ]; then
    gcc -static -O2 app/glibc_evt.c -o app/glibc_evt
    dd if=app/glibc_evt of=boot/floppy.img bs=512 seek=101000 conv=notrunc status=none
    echo "    glibc_evt: $(wc -c < app/glibc_evt) 字节 → 扇区 101000"
fi
if [ -f app/glibc_sched.c ]; then
    gcc -static -O2 app/glibc_sched.c -o app/glibc_sched -lpthread
    dd if=app/glibc_sched of=boot/floppy.img bs=512 seek=105000 conv=notrunc status=none
    echo "    glibc_sched: $(wc -c < app/glibc_sched) 字节 → 扇区 105000"
fi

# v1.70：兼容层验收（小调用+procfs）→ 107000 号扇区，linuxsys 命令加载
if [ -f app/glibc_sys.c ]; then
    gcc -static -O2 app/glibc_sys.c -o app/glibc_sys
    dd if=app/glibc_sys of=boot/floppy.img bs=512 seek=107000 conv=notrunc status=none
    echo "    glibc_sys: $(wc -c < app/glibc_sys) 字节 → 扇区 107000"
fi

# v1.68：timerfd 裸调诊断 → 103000 号扇区，linuxtfd 命令加载
if [ -f app/tfd_debug.c ]; then
    gcc -static -O2 app/tfd_debug.c -o app/tfd_debug
    dd if=app/tfd_debug of=boot/floppy.img bs=512 seek=103000 conv=notrunc status=none
    echo "    tfd_debug: $(wc -c < app/tfd_debug) 字节 → 扇区 103000"
fi

# v1.72：系统级 glibc 运行时——动态库装进系统镜像
# （libm/libgcc_s/libpthread/libdl/librt 整块放裸扇区，vfs.c libtab
#   按「/lib 任意路径 + 文件名」认领，ld.so 搜索路径/LD_LIBRARY_PATH
#   天然成立；扇区号与 kernel.h 的 RAW_LIB*_LBA 一一对应）
LIBDIR=/lib/x86_64-linux-gnu
if [ -f "$LIBDIR/libm.so.6" ]; then
    dd if="$LIBDIR/libm.so.6"      of=boot/floppy.img bs=512 seek=109000 conv=notrunc status=none
    dd if="$LIBDIR/libgcc_s.so.1"  of=boot/floppy.img bs=512 seek=111000 conv=notrunc status=none
    dd if="$LIBDIR/libpthread.so.0" of=boot/floppy.img bs=512 seek=113000 conv=notrunc status=none
    dd if="$LIBDIR/libdl.so.2"     of=boot/floppy.img bs=512 seek=113100 conv=notrunc status=none
    dd if="$LIBDIR/librt.so.1"     of=boot/floppy.img bs=512 seek=113200 conv=notrunc status=none
    echo "    libm/libgcc_s/libpthread/libdl/librt → 扇区 109000~113200"
else
    echo "    [警告] 找不到系统动态库，linuxm 将不可用"
fi

# v1.72：libm 动态验收 → 116000 号扇区，linuxm 命令加载
# （DT_NEEDED 同时带 libc.so.6 + libm.so.6，验库搜索路径；librt 尾约
#   113229，116000 起干净）
if [ -f app/glibc_math.c ]; then
    gcc -no-pie -O2 app/glibc_math.c -o app/glibc_math -lm
    dd if=app/glibc_math of=boot/floppy.img bs=512 seek=116000 conv=notrunc status=none
    echo "    glibc_math: $(wc -c < app/glibc_math) 字节 → 扇区 116000"
fi

# v1.73：调用表对齐验收 → 118000 号扇区，linux17 命令加载
# （math 尾约 116100，118000 起干净）
if [ -f app/glibc_v173.c ]; then
    gcc -static -O2 app/glibc_v173.c -o app/glibc_v173
    dd if=app/glibc_v173 of=boot/floppy.img bs=512 seek=118000 conv=notrunc status=none
    echo "    glibc_v173: $(wc -c < app/glibc_v173) 字节 → 扇区 118000"
fi

# v1.74：性能基准 → 120000 号扇区，bench 命令加载
# （v173 尾约 118200，120000 起干净；静态链接——pthread 走 glibc_pt
#   同款路数，避开动态 libpthread 桩的坑）
if [ -f app/glibc_bench.c ]; then
    gcc -static -O2 app/glibc_bench.c -o app/glibc_bench
    dd if=app/glibc_bench of=boot/floppy.img bs=512 seek=120000 conv=notrunc status=none
    echo "    glibc_bench: $(wc -c < app/glibc_bench) 字节 → 扇区 120000"
fi

# v1.74：fbdev 图形验收 → 122000 号扇区，gdemo 命令加载
# （bench 尾约 121600，122000 起干净；静态 glibc，8.3MB malloc 走 mmap）
if [ -f app/glibc_gfx.c ]; then
    gcc -static -O2 app/glibc_gfx.c -o app/glibc_gfx
    dd if=app/glibc_gfx of=boot/floppy.img bs=512 seek=122000 conv=notrunc status=none
    echo "    glibc_gfx: $(wc -c < app/glibc_gfx) 字节 → 扇区 122000"
fi

# v1.1：第二块硬盘（主通道从盘）。v1.71：MFS 搬来这（LBA 2048 起，
# 63000 数据块 ≈ 31.5MB，尾约 65129 扇区），扩到 40MB 留余量
if [ ! -f boot/disk2.img ]; then
    truncate -s 40M boot/disk2.img
fi
truncate -s 40M boot/disk2.img

# v1.79：第三块硬盘（副通道主盘）——火狐文件仓 disk3，512MB sparse。
# 内容由 ff_port/ff_pack.py 打包（表 + 连续扇区段），build 只保证盘在。
if [ ! -f boot/disk3.img ]; then
    truncate -s 512M boot/disk3.img
fi

echo "构建完成：boot/floppy.img"

# v1.74 山②：内存管理验收 → 124000 号扇区，memtest 命令加载
# （gfx 尾约 123800，124000 起干净；静态 glibc，约 800KB 也顺带验大 ELF 流式装载）
if [ -f app/glibc_mem.c ]; then
    gcc -static -O2 app/glibc_mem.c -o app/glibc_mem
    dd if=app/glibc_mem of=boot/floppy.img bs=512 seek=124000 conv=notrunc status=none
    echo "    glibc_mem: $(wc -c < app/glibc_mem) 字节 → 扇区 124000"
fi

# v1.75 山③：火狐地基 syscall 验收 → 126000 号扇区，linuxff 命令加载
# （mem 尾约 124800，126000 起干净；静态 glibc——pthread robust 属性
#  inotify 三件套 memfd+ftruncate+MAP_SHARED 共享映射都在这验）
if [ -f app/glibc_ff.c ]; then
    gcc -static -O2 app/glibc_ff.c -o app/glibc_ff -lpthread
    dd if=app/glibc_ff of=boot/floppy.img bs=512 seek=126000 conv=notrunc status=none
    echo "    glibc_ff: $(wc -c < app/glibc_ff) 字节 → 扇区 126000"
fi

# v1.75 山④：widget 地基验收 → 128000 号扇区，linuxwg 命令加载
# （ff 924KB≈1805 扇区，尾约 127805，128000 起干净；wgx.h 首个用户：
#  fbdev 表面+窗口+8x8 文字+键盘鼠标事件循环，ESC 退出 code 42）
if [ -f app/glibc_wg.c ]; then
    gcc -static -O2 app/glibc_wg.c -o app/glibc_wg
    dd if=app/glibc_wg of=boot/floppy.img bs=512 seek=128000 conv=notrunc status=none
    echo "    glibc_wg: $(wc -c < app/glibc_wg) 字节 → 扇区 128000"
fi

# v1.76 山⑤：/dev/fb0 帧缓冲设备验收 → 130000 号扇区，fbtest 命令加载
# （wg 789800≈1543 扇区，尾约 129543，130000 起干净；照 links fb 驱动
#  进门四件事走一遍：open→ioctl 问参数→mmap 显存→直写上屏读回）
if [ -f app/glibc_fbtest.c ]; then
    gcc -static -O2 app/glibc_fbtest.c -o app/glibc_fbtest
    dd if=app/glibc_fbtest of=boot/floppy.img bs=512 seek=130000 conv=notrunc status=none
    echo "    glibc_fbtest: $(wc -c < app/glibc_fbtest) 字节 → 扇区 130000"
fi

# v1.76 山⑤：links 图形版（musl 静态 + libpng，fb 驱动）→ 132000 号扇区
# （4.78MB≈9330 扇区，74000 老窝到 ai 81000 只有 3.58MB 装不下；
#  fbtest 尾约 131534，132000 起干净，镜像长到 ~72MB。
#  源码构建配方见 app/build-links-gfx.sh：/tmp/ffx 下 zlib+libpng
#  musl 静态编译 + gpm 桩库，configure --enable-graphics）
if [ -f app/links.gfx.static ]; then
    dd if=app/links.gfx.static of=boot/floppy.img bs=512 seek=132000 conv=notrunc status=none
    echo "    links.gfx: $(wc -c < app/links.gfx.static) 字节 → 扇区 132000"
fi

# v1.79：disk3 火狐仓验收 → 142000 号扇区，ffxtest 命令加载
# （links.gfx 尾约 141560，142000 起干净；glibc 文件 API 打 /ffx/ 路径）
if [ -f app/glibc_ffx.c ]; then
    gcc -static -O2 app/glibc_ffx.c -o app/glibc_ffx
    dd if=app/glibc_ffx of=boot/floppy.img bs=512 seek=142000 conv=notrunc status=none
    echo "    glibc_ffx: $(wc -c < app/glibc_ffx) 字节 → 扇区 142000"
fi
