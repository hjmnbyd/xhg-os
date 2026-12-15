#!/bin/sh
# XHG Turbo X V0.9 freestanding 64-bit kernel build + bootable floppy image.
set -eu
cd "$(dirname "$0")"

CC=${CC:-gcc}
CFLAGS="-m64 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -fno-builtin -nostdlib -Os -Wall -mno-mmx -mno-sse -mno-sse2 -mno-sse3 -mno-red-zone -ffunction-sections -fdata-sections"

mkdir -p build
rm -f build/*.o build/*.elf build/*.bin build/*.img

echo "[1/6] Assembling BIOS boot sector..."
nasm -f bin boot/boot.S -o build/boot.bin

echo "[2/6] Assembling 64-bit entry..."
"$CC" $CFLAGS -c kernel/entry.S -o build/entry.o

echo "[3/6] Assembling interrupt frame stub and context switch..."
"$CC" $CFLAGS -c kernel/isr.S -o build/isr.o
"$CC" $CFLAGS -c kernel/switch.S -o build/switch.o

echo "[4/6] Compiling kernel C sources..."
for f in kernel/*.c; do
    base=$(basename "$f" .c)
    "$CC" $CFLAGS -c "$f" -o "build/$base.o"
done

echo "[4b/6] Building embedded ring-3 user programs..."
mkdir -p build/user
for u in u_a u_b u_c u_d; do
    "$CC" $CFLAGS -c user/$u.S -o build/user/$u.o
    ld -Ttext=0x700000000000 -o build/user/$u.elf build/user/$u.o
    # Embed the full ELF file (header + program headers), not the raw segment bytes.
    # Run objcopy from build/user so the symbol is _binary_<u>_elf_start; the
    # blob object lands in build/ for the kernel link, while the raw user .o
    # stays in build/user/ and is not linked into the kernel.
    ( cd build/user && objcopy -I binary -O elf64-x86-64 $u.elf ../${u}_blob.o )
done

echo "[5/6] Linking kernel..."
ld -T kernel/link.ld --gc-sections \
   --undefined=xhg_syscall \
   --undefined=elf_load \
   --undefined=xhg_isr_common \
   --undefined=kmalloc \
   --undefined=vm_map_region \
   --undefined=task_yield \
   --undefined=user_launch \
   -o build/kernel.elf build/*.o
objcopy -O binary build/kernel.elf build/kernel.bin

echo "[6/6] Assembling bootable floppy image (1.44 MB)..."
dd if=build/boot.bin of=build/floppy.img bs=512 count=1 conv=notrunc 2>/dev/null
dd if=build/kernel.bin of=build/floppy.img bs=512 seek=1 conv=notrunc 2>/dev/null
truncate -s 1474560 build/floppy.img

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

echo "boot.bin: $(wc -c < build/boot.bin) bytes"
echo "kernel.bin: $KBYTES bytes"
echo "__bss_end: $BEND"
echo "floppy.img: $(wc -c < build/floppy.img) bytes"
echo "Build complete: turbo-x/build/kernel.elf, kernel.bin, floppy.img"
