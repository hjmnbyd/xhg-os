#!/bin/sh
# XHG Turbo X V0.9 freestanding 64-bit kernel build + bootable floppy image.
set -eu
cd "$(dirname "$0")"

CC=${CC:-gcc}
CFLAGS="-m64 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -fno-builtin -nostdlib -Os -Wall -mno-mmx -mno-sse -mno-sse2 -mno-sse3 -mno-red-zone -ffunction-sections -fdata-sections"

# V1.3: optional test builds. XHG_AUTO_TEST=1 builds the kernel spin
# preemption regression image; XHG_AUTO_USER=1 builds the ring-3 user
# regression image. Default build is the normal boot image.
EXTRA_CFLAGS=""
IMG_NAME="floppy.img"
if [ "${XHG_AUTO_TEST:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_TEST"
    IMG_NAME="floppy_test.img"
elif [ "${XHG_AUTO_USER:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_USER"
    IMG_NAME="floppy_user.img"
elif [ "${XHG_AUTO_FAULT:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_FAULT"
    IMG_NAME="floppy_fault.img"
elif [ "${XHG_AUTO_DISK:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_DISK"
    IMG_NAME="floppy_disk.img"
elif [ "${XHG_AUTO_DISK_VERIFY:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_DISK_VERIFY"
    IMG_NAME="floppy_disk_verify.img"
elif [ "${XHG_AUTO_DISK_UNLINK:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_DISK_UNLINK"
    IMG_NAME="floppy_unlink.img"
elif [ "${XHG_AUTO_DISK_UNLINK_VERIFY:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_DISK_UNLINK_VERIFY"
    IMG_NAME="floppy_unlink_verify.img"
elif [ "${XHG_AUTO_DISK_USER:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_DISK_USER"
    IMG_NAME="floppy_disk_user.img"
elif [ "${XHG_AUTO_DISK_USER_VERIFY:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_DISK_USER_VERIFY"
    IMG_NAME="floppy_disk_user_verify.img"
elif [ "${XHG_AUTO_WAIT:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_WAIT"
    IMG_NAME="floppy_wait.img"
elif [ "${XHG_AUTO_WAIT2:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_WAIT2"
    IMG_NAME="floppy_wait2.img"
elif [ "${XHG_AUTO_SEM:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_SEM"
    IMG_NAME="floppy_sem.img"
elif [ "${XHG_AUTO_SEM2:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_SEM2"
    IMG_NAME="floppy_sem2.img"
elif [ "${XHG_AUTO_SEM3:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_SEM3"
    IMG_NAME="floppy_sem3.img"
elif [ "${XHG_AUTO_SEM4:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_SEM4"
    IMG_NAME="floppy_sem4.img"
elif [ "${XHG_AUTO_DISK_MULTI:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_DISK_MULTI"
    IMG_NAME="floppy_multi.img"
elif [ "${XHG_AUTO_DISK_DEFRAG:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_DISK_DEFRAG"
    IMG_NAME="floppy_defrag.img"
elif [ "${XHG_AUTO_DISK_CONCURRENT:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_DISK_CONCURRENT"
    IMG_NAME="floppy_concurrent.img"
elif [ "${XHG_AUTO_FD_LOCK:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_FD_LOCK"
    IMG_NAME="floppy_fdlock.img"
elif [ "${XHG_AUTO_FD_PERPROC:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_FD_PERPROC"
    IMG_NAME="floppy_fdperproc.img"
elif [ "${XHG_AUTO_FD_QUOTA:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_FD_QUOTA"
    IMG_NAME="floppy_fdquota.img"
elif [ "${XHG_AUTO_FD_LIMIT:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_FD_LIMIT"
    IMG_NAME="floppy_fdlimit.img"
elif [ "${XHG_AUTO_FD_GLOBAL:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_FD_GLOBAL"
    IMG_NAME="floppy_fdglobal.img"
elif [ "${XHG_AUTO_FD_SEEK:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_FD_SEEK"
    IMG_NAME="floppy_fdseek.img"
elif [ "${XHG_AUTO_FD_REF:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_FD_REF"
    IMG_NAME="floppy_fdref.img"
elif [ "${XHG_AUTO_FD_FILES:-0}" = "1" ]; then
    EXTRA_CFLAGS="-DXHG_AUTO_FD_FILES"
    IMG_NAME="floppy_fdfiles.img"
fi
CFLAGS="$CFLAGS $EXTRA_CFLAGS"

# V1.13: only embed the user programs the active test mode actually needs,
# so kernel.bin stays within the boot sector's 64KB read window.
PROGS="u_a u_b u_c u_d u_e u_f u_g u_h u_i u_j u_k u_l u_m u_n u_o u_p u_q u_r u_s u_t u_v u_w u_x u_y u_z u_aa u_ab"
if [ "${XHG_AUTO_DISK_CONCURRENT:-0}" = "1" ]; then
    PROGS="u_an u_ao u_ap u_aq u_ar u_as"
elif [ "${XHG_AUTO_FD_LOCK:-0}" = "1" ]; then
    PROGS="u_at u_au u_av u_aw u_ax u_ay"
elif [ "${XHG_AUTO_FD_PERPROC:-0}" = "1" ]; then
    PROGS="u_ba u_bb u_bc u_bd u_be u_bf"
elif [ "${XHG_AUTO_FD_QUOTA:-0}" = "1" ]; then
    PROGS="u_bg"
elif [ "${XHG_AUTO_FD_LIMIT:-0}" = "1" ]; then
    PROGS="u_bh"
elif [ "${XHG_AUTO_FD_GLOBAL:-0}" = "1" ]; then
    PROGS="u_bi u_bj"
elif [ "${XHG_AUTO_FD_SEEK:-0}" = "1" ]; then
    PROGS="u_bk"
elif [ "${XHG_AUTO_FD_REF:-0}" = "1" ]; then
    PROGS="u_bl"
elif [ "${XHG_AUTO_FD_FILES:-0}" = "1" ]; then
    PROGS="u_bm"
elif [ "${XHG_AUTO_SEM4:-0}" = "1" ]; then
    PROGS="u_ah u_ai u_aj u_ak u_al u_am"
elif [ "${XHG_AUTO_SEM3:-0}" = "1" ]; then
    PROGS="u_ac u_ad u_ae u_af u_ag"
elif [ "${XHG_AUTO_SEM2:-0}" = "1" ]; then
    PROGS="u_v u_w u_x u_y u_z u_aa u_ab"
elif [ "${XHG_AUTO_SEM:-0}" = "1" ]; then
    PROGS="u_o u_p u_q u_r u_s u_t"
elif [ "${XHG_AUTO_WAIT2:-0}" = "1" ]; then
    PROGS="u_i u_j u_k u_l u_m u_n"
elif [ "${XHG_AUTO_WAIT:-0}" = "1" ]; then
    PROGS="u_g u_h"
elif [ "${XHG_AUTO_FAULT:-0}" = "1" ]; then
    PROGS="u_e u_a"
fi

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
for u in $PROGS; do
    "$CC" $CFLAGS -c user/$u.S -o build/user/$u.o
    # V1.3: single-segment user linker script (one PT_LOAD, no extra ELF-header
    # segment at 0x6ffffffff000).
    ld -T user/user.ld -o build/user/$u.elf build/user/$u.o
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
dd if=build/boot.bin of=build/$IMG_NAME bs=512 count=1 conv=notrunc 2>/dev/null
dd if=build/kernel.bin of=build/$IMG_NAME bs=512 seek=1 conv=notrunc 2>/dev/null
truncate -s 1474560 build/$IMG_NAME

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
echo "$IMG_NAME: $(wc -c < build/$IMG_NAME) bytes"
echo "Build complete: turbo-x/build/kernel.elf, kernel.bin, $IMG_NAME"
