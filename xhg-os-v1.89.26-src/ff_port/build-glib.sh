#!/bin/sh
# M2：GLib 2.78.4 musl 编译配方（夜战 2026-12-07 实测通过）
# 产物：/tmp/ffx/sys/lib/x86_64-linux-gnu/{libglib,libgobject,libgio,libgmodule,libgthread}-2.0.so
# 前置（沙箱重置后按序重建）：
#   1. musl 工具链 /root/workspace/.local/musl（links 时代已装）
#   2. musl include 补内核 UAPI 头：
#        cp -rn /usr/include/linux /root/workspace/.local/musl/include/
#        cp -rL /usr/include/x86_64-linux-gnu/asm /root/workspace/.local/musl/include/asm
#        （libffi tramp.c 还要 linux/limits.h，musl 自带 limits.h 即可，源码里 sed 替换）
#   3. musl 动态装载器注册（musl 动态程序宿主可跑）：
#        ln -sf /root/workspace/.local/musl/lib/libc.so /lib/ld-musl-x86_64.so.1
#   4. pkgconf：源码 https://distfiles.ariadne.space/pkgconf/pkgconf-2.1.0.tar.xz
#        ./configure --prefix=/root/workspace/.local/pkgconf CC=gcc && make install
#        ln -sf /root/workspace/.local/pkgconf/bin/pkgconf /root/workspace/.local/bin/pkg-config
#   5. meson+ninja：pip install 进 /root/workspace/.local/python/default（wheel 备份 aptcache/pip/）
#   6. libffi 3.4.6 + pcre2 10.42 musl 静态装 /tmp/ffx/sys（--disable-shared --enable-static，
#      CC="musl-gcc -static"）
#   7. zlib 1.3.1 重编 PIC（GLib 要链进 .so，非 PIC 的 libz.a 会链接失败）：
#        CC=musl-gcc CFLAGS="-O2 -fPIC" ./configure --prefix=/tmp/ffx/sys --static
# 构建：
export PATH=/root/workspace/.local/python/default/bin:$PATH
export PKG_CONFIG_PATH=/tmp/ffx/sys/lib/pkgconfig
export CC=/root/workspace/.local/musl/bin/musl-gcc
cd /tmp/glib-2.78.4
meson setup _build --prefix=/tmp/ffx/sys \
  -Dc_args="-I/tmp/ffx/sys/include" -Dc_link_args="-L/tmp/ffx/sys/lib" \
  -Dselinux=disabled -Dlibmount=disabled -Dtests=false -Dman=false \
  -Ddtrace=false -Dsystemtap=false -Dgtk_doc=false -Dsysprof=disabled \
  -Dnls=disabled -Dlibelf=disabled
ninja -C _build -j4 && ninja -C _build install
# 验证：LD_LIBRARY_PATH=/tmp/ffx/sys/lib/x86_64-linux-gnu /tmp/ffx/sys/bin/gdbus --help
