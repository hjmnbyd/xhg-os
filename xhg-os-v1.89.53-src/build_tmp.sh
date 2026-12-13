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

echo "[1/5] 引导扇区与第二阶段..."
nasm -f bin boot/boot.asm   -o boot/boot.bin
nasm -f bin boot/stage2.asm -o boot/stage2.bin

echo "[2/5] 内核汇编部分..."
nasm -f elf64 kernel/isr.asm          -o kernel/isr.o
nasm -f elf64 kernel/kernel_entry.asm -o kernel/kernel_entry.o
nasm -f elf64 kernel/user.asm         -o kernel/user.o

echo "[3/5] 内核 C 部分..."
CFLAGS="-m64 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -fno-builtin -nostdlib -O2 -Wall -mno-mmx -mno-sse -mno-sse2 -mno-sse3 -mno-red-zone"
for f in kernel/*.c; do
    gcc $CFLAGS -c "$f" -o "${f%.c}.o"
done

echo "[4/5] 链接内核..."
ld -T kernel/link.ld -o kernel/kernel.elf kernel/*.o
objcopy -O binary kernel/kernel.elf kernel/kernel.bin
echo "    kernel.bin: $(wc -c < kernel/kernel.bin) 字节"

echo "[5/5] 组装磁盘镜像..."
cat boot/boot.bin boot/stage2.bin > boot/floppy.img
truncate -s 1024 boot/floppy.img
cat kernel/kernel.bin >> boot/floppy.img
# 磁盘扩到 64MB（用户定的标准配置）
truncate -s 64M boot/floppy.img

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
    dd if=app/app3.elf of=boot/floppy.img bs=512 seek=400 conv=notrunc status=none
    echo "    app3.elf: $(wc -c < app/app3.elf) 字节 → 扇区 400"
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

# v1.36：links 文本浏览器（现成网页渲染器，静态 musl）→ 74000 号扇区
# （mksample 尾约 72001，74000 起干净；links 约 3000 扇区占 74000~77000）
if [ -f app/links.static ]; then
    dd if=app/links.static of=boot/floppy.img bs=512 seek=74000 conv=notrunc status=none
    echo "    links.static: $(wc -c < app/links.static) 字节 → 扇区 74000"
else
    echo "    [提示] 缺 app/links.static，links 命令将不可用（构建方法见 app/build-links.sh）"
fi

# v1.40：tls_test（musl 静态 + mbedTLS，HTTPS 客户端）→ 80000 号扇区
# （links 尾约 77000，80000 起干净；185KB 约 380 扇区）
if [ -f app/tls_test.static ]; then
    dd if=app/tls_test.static of=boot/floppy.img bs=512 seek=80000 conv=notrunc status=none
    echo "    tls_test.static: $(wc -c < app/tls_test.static) 字节 → 扇区 80000"
else
    echo "    [提示] 缺 app/tls_test.static，tls 命令将不可用（构建方法见 app/build-tls.sh）"
fi

# v1.40：ai 聊天骨架（GLM chat/completions）→ 81000 号扇区
if [ -f app/ai.static ]; then
    dd if=app/ai.static of=boot/floppy.img bs=512 seek=81000 conv=notrunc status=none
    echo "    ai.static: $(wc -c < app/ai.static) 字节 → 扇区 81000"
else
    echo "    [提示] 缺 app/ai.static，ai 命令将不可用（构建方法见 app/build-tls.sh）"
fi

# v1.34：XHG 内核指纹封印 → LBA 350（v1.35 内核只读区涨过 137216 字节后，
# 原 LBA 270 落进内核镜像自身+引导第五段装载范围（LBA 1-320），封印覆盖
# 内核尾部必 TAMPER 误报——挪到 350：装载区外、app3（400）之前）。
# 只算只读区（.text+.rodata，0x8200 起 __ro_end 止）——.data 开机后
# 会变，封它必冤枉。封印工具与内核共用 kernel/xhg.h 一份实现。
if [ -f tools/xhgseal.c ]; then
    gcc -O2 -o tools/xhgseal tools/xhgseal.c
    RO_END=$(nm kernel/kernel.elf | awk '$3=="__ro_end" { print "0x" $1 }')
    RO_OFF=$(( RO_END - 0x8200 ))
    tools/xhgseal kernel/kernel.bin "$RO_OFF" boot/xhgseal.bin
    dd if=boot/xhgseal.bin of=boot/floppy.img bs=512 seek=390 conv=notrunc status=none
    echo "    XHG seal: ro_end_off=$RO_OFF → 扇区 390"
fi

# v1.1：第二块硬盘（主通道从盘），32MB，没有就建一个空盘
if [ ! -f boot/disk2.img ]; then
    truncate -s 32M boot/disk2.img
fi

echo "构建完成：boot/floppy.img"
