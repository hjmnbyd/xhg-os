#!/bin/sh
# v1.76 山⑤：构建 links 2.29 图形版（fb 驱动）→ app/links.gfx.static
# 依赖（都在 /tmp/ffx，沙箱重置后需重建）：
#   1. musl 工具链 /root/workspace/.local/musl（configure --prefix 后 make install）
#   2. zlib-1.3.1：CC=musl-gcc ./configure --prefix=/tmp/ffx/sys && make && make install
#   3. libpng-1.6.43：
#      CC="musl-gcc -static" ./configure --prefix=/tmp/ffx/sys --enable-static
#        --disable-shared --disable-tools
#        CPPFLAGS="-I/tmp/ffx/sys/include" LDFLAGS="-L/tmp/ffx/sys/lib"
#      && make && make install
#      （另需 ln -s libpng16/png.h /tmp/ffx/sys/include/png.h、
#        ln -s libpng16.a /tmp/ffx/sys/lib/libpng.a）
#   4. gpm 桩：/tmp/ffx/sys/include/gpm.h + libgpm.a（空实现，
#      Gpm_Open 恒回 -1，鼠标自动退回 /dev/input/mice 路线）
#   5. 内核 UAPI 头：/usr/include/linux/{fb,kd,vt,types,stddef,i2c,ioctl,
#      posix_types}.h + asm*/ 链拷进 /tmp/ffx/sys/include（musl 不带）
#   6. links-2.29 配置：
#      CC="musl-gcc -static" CPPFLAGS="-I/tmp/ffx/sys/include
#        -I/tmp/ffx/sys/include/libpng16" LDFLAGS="-L/tmp/ffx/sys/lib"
#        LIBS="-lpng -lz -lgpm" ./configure --enable-graphics --disable-ssl
#        --disable-nls --without-x --without-freetype --without-libjpeg
#        --without-openmp
# 用法：./build-links-gfx.sh [links 源码目录]（默认 /tmp/ffx/links-2.29）
set -e
SRC="${1:-/tmp/ffx/links-2.29}"
MUSL=/root/workspace/.local/musl/bin/musl-gcc
[ -x "$MUSL" ] || { echo "缺 musl-gcc（$MUSL）"; exit 1; }
[ -f "$SRC/Makefile" ] || { echo "links 源码未配置，先按文件头配方 configure"; exit 1; }
make -C "$SRC" -j4
strip "$SRC/links"
cp "$SRC/links" "$(dirname "$0")/links.gfx.static"
echo "完成：$(wc -c < "$(dirname "$0")/links.gfx.static") 字节 → app/links.gfx.static（build.sh 烧到 132000）"
