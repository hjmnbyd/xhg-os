#!/bin/sh
# v1.51 联调构建：带 -DX509_TEST_ANCHOR 的内核 → boot/floppy_test.img
set -e
cd "$(dirname "$0")/.."
mkdir -p .tmp/testobj
CF="-m64 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -fno-builtin -nostdlib -O2 -Wall -mno-mmx -mno-sse -mno-sse2 -mno-sse3 -mno-red-zone -DX509_TEST_ANCHOR"
for f in kernel/*.c; do
    gcc $CF -c "$f" -o ".tmp/testobj/$(basename "${f%.c}").o"
done
nasm -f elf64 kernel/isr.asm -o .tmp/testobj/asm_isr.o
nasm -f elf64 kernel/user.asm -o .tmp/testobj/asm_user.o
# link.ld 硬引用 kernel/kernel_entry.o，直接复用官方构建产物（汇编无测试锚开关）
ld -T kernel/link.ld -o .tmp/testobj/kernel_test.elf .tmp/testobj/*.o
objcopy -O binary .tmp/testobj/kernel_test.elf .tmp/testobj/kernel_test.bin
wc -c .tmp/testobj/kernel_test.bin
cp boot/floppy.img boot/floppy_test.img
dd if=.tmp/testobj/kernel_test.bin of=boot/floppy_test.img bs=512 seek=2 conv=notrunc status=none
echo TEST-IMAGE-OK
