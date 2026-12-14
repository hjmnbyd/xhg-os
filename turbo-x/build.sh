#!/bin/sh
# XHG Turbo X V0.3 freestanding 64-bit kernel build.
set -eu
cd "$(dirname "$0")"

CC=${CC:-gcc}
CFLAGS="-m64 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -fno-builtin -nostdlib -Os -Wall -mno-mmx -mno-sse -mno-sse2 -mno-sse3 -mno-red-zone -ffunction-sections -fdata-sections"

mkdir -p build
rm -f build/*.o build/*.elf build/*.bin

echo "[1/5] Assembling 64-bit entry..."
"$CC" $CFLAGS -c kernel/entry.S -o build/entry.o

echo "[2/5] Assembling interrupt frame stub and context switch..."
"$CC" $CFLAGS -c kernel/isr.S -o build/isr.o
"$CC" $CFLAGS -c kernel/switch.S -o build/switch.o

echo "[3/5] Compiling kernel C sources..."
for f in kernel/*.c; do
    base=$(basename "$f" .c)
    "$CC" $CFLAGS -c "$f" -o "build/$base.o"
done

echo "[4/5] Linking kernel..."
ld -T kernel/link.ld --gc-sections \
   --undefined=xhg_syscall \
   --undefined=elf_load \
   --undefined=xhg_isr_common \
   --undefined=kmalloc \
   --undefined=vm_map_region \
   --undefined=task_yield \
   -o build/kernel.elf build/*.o
objcopy -O binary build/kernel.elf build/kernel.bin

echo "[5/5] Checking image and BSS..."
KBYTES=$(wc -c < build/kernel.bin)
BEND=$(nm build/kernel.elf | awk '$3=="__bss_end" {print $1}')
if [ -z "$BEND" ]; then
    BEND=0
else
    BEND=$(python3 -c "import sys; print(int(sys.argv[1], 16))" "${BEND#0x}")
fi

if [ "$BEND" -gt $((0x4500000)) ]; then
    echo "error: __bss_end=$BEND exceeds 0x4500000"
    exit 1
fi

echo "kernel.bin: $KBYTES bytes"
echo "__bss_end: $BEND"
echo "Build complete: turbo-x/build/kernel.elf and turbo-x/build/kernel.bin"
